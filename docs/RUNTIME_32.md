# Runtime `0.2.0-ps5steam.32` — natywny WoW64 w procesach pomocniczych (C39)

[English version](en/RUNTIME_32.md)

Stan: 2026-11-18 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.31` ([RUNTIME_31.md](RUNTIME_31.md)). Zmieniają się
**`pw_child.elf`** (ładowacz procesów pomocniczych daje ntdll własną instrukcję `syscall`), **`eboot.bin`** tytułu (ta sama seria
forka, nowy build id; kod tytułu bez zmian) i z modułów Wine **`ntdll.prx`** z **`ntdll.prx.elf`** (łatka Wine 1233; seria 276
łatek). Pozostałe moduły Wine, RADV, DXVK, VKD3D-Proton i szablon prefiksu (poza wersją w `template.json`) są bajt w bajt jak w
`.31`. **Żaden nowy plik** nie trafia do pakietu (poza źródłem łatki 0102).

| Łatka | Co |
| --- | --- |
| fork **0102** | ładowacz dziecka (`native/child/pw_child.c`): instrukcja `syscall; jb; ret` we własnym kodzie, przekazana ntdll przez `__wine_ps5_set_helper_syscall` przed startem wątku Wine, i linia `native WoW64: this loader's syscall instruction given to ntdll`; reguły `wine/ps5/children/pw_children_kernel.h` (czyste, test hosta `test_pw_children_kernel`); eksport ntdll i nagłówek w `tools/build_wine_ps5.sh` (i jego test `tests/test_build_wine_ps5.py`), nagłówek także w `tools/build_host_wine.sh` |
| Wine **1233** (w forku 0102) | ntdll (`signal_x86_64.c`): tylko proces pomocniczy, tylko gdy wyszukiwanie łatki 0883 nic nie znalazło i tylko po dowodzie jak w 0883 bierze instrukcję ładowacza; potem sprawdzenie ramki sygnału i gotowość jak w tytule; jedna nowa linia pomocnika (`helper native caps`); `PW_CHILD_NATIVE_WOW64=0` zostawia pomocnika na tłumaczu; tytuł bez zmian |

## 1. Dlaczego

Próba na konsoli 2026-11-18 (runtime `.31`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`), log
`PW_CHILD 204:` (renderer CEF 75, program 32-bitowy w procesie pomocniczym):

- Hydraulika IPC działa: `PW_CHILDREN shm probe … map=0 read=ok write=ok`, `census2 section_fds=121 section_views=23
  fd_send_failed=0 dup_handles=15 inherited=7`.
- Renderer staje po ok. 5 s (`PW_CHILDREN idle pid=204 threads=10 last_request_s=5 requests=3286`).
- **WoW64 natywny w pomocniku nie startuje:** `wine-ps5: helper process: native WoW64 caps 0: libkernel syscall 0, sysarch 0,
  cs 0x43, ds 0x3b, xstate features 0x7, signal xstate size 320` i `wow64native asked for native caps (version 1): 0, it needs
  0x7` → `err:wow:process_init wow64native.dll did not start (c00000bb); using wowprospero.dll`. Renderer 32-bit działa więc na
  tłumaczu `wowprospero`, a w tytule ta sama gra ma `wow64native initialized: cs32=0033 ss32=003b cs64=0043 avx=1`.

Skąd zero: łatka Wine 0883 rejestruje procedury sygnałów Wine przez **własne `sigaction` jądra** (wywołanie systemowe 416, bo
opakowanie libkernel wchodzi do procedury przez kod, który czyta TLS przez `%fs`, a w kodzie 32-bitowym `%fs` ma TEB gościa).
Instrukcję `syscall` bierze z libkernel tytułu: rekord modułu uchwytu `0x2001` o nazwie `libkernel.sprx`, `getppid + 10`
(`native_libkernel_resolver.c`). Bez niej `caps` = 0, a `wow64native` wymaga 7. Proces pomocniczy działa w nośniku elfldr: jego
libkernel to `libkernel_sys.sprx` pod uchwytem `0x1` (PS5_MihawkOS `ee6f530`, `docs/IA32_DESIGN.md`, M0; nasz ładowacz:
`libkernel candidate 0: (fixed), handle 0x1`, `libkernel by candidate 109 0`), lista modułów ma jeden moduł
(`modules 1 (list 0)`, `eboot.bin 0x400000-0x584000`) — wyszukiwanie 0883 nie znajduje nic i zeruje oba pola (stąd
`sysarch 0`, choć import `sysarch` ntdll jest rozwiązany). Selektory (`cs 0x43`, `ds 0x3b`), układ xstate (7, 320) — jak w tytule.

MihawkOS zmierzył w procesach payloadu (M0): kod 32-bitowy działa pod selektorem GDT `0x33` (to `cs32_sel` FreeBSD i
`PW_NATIVE_CS32` naszego `wow64native`), LDT użytkownika nie ma (`I386_SET_LDT`/`GET_LDT`: `EINVAL`) — niepotrzebne, `sigaction`
jądra przez surowe `syscall()` SDK payloadu działa, a jego ładowacz pomocników daje ntdll właśnie taki surowy `sigaction`
(`__wine_ps5_set_payload_sigaction`, „a payload may make the system call”). `syscall()` SDK v0.44 to instrukcja `syscall` we
własnym kodzie payloadu (sprawdzone deasemblacją `libc.a`).

**Anomalia tłumacza (`syscall 0x43 came back replaced`).** W tabeli 32-bitowej Wine (`dlls/ntdll/ntsyscalls.h`) `0x43` to
**`NtContinue`**, a `0xd5` to **`NtRaiseException`**. Oba z definicji podmieniają kontekst wątku, więc `wowprospero` widzi flagę
`RESET_STATE` i loguje `log_reset` (pierwsze 64 każdego rodzaju). Dla nowego wątku `LdrInitializeThunk` kończy się `NtContinue` z
kontekstem startowym, który Wine buduje z `Eax` = procedura startowa wątku i `Eip` = `RtlUserThreadStart`
(`dlls/ntdll/unix/signal_x86_64.c`) — stąd „status” wyglądający jak adres (`0x68e74430` dla czterech wątków z tą samą procedurą)
i `eip … -> 0x6d82e450` (`RtlUserThreadStart` w 32-bitowym ntdll pod `0x6D820000`). `0xd5` → `eip … -> 0x6d82e34c`
(`KiUserExceptionDispatcher`) to wyjątki programu (CEF zgłasza je np. do nazywania wątków). To nie jest błąd startu wątków ani
przyczyna przestoju; linie są też w `.30`/`hang` (zawsze tylko w pomocnikach — tytuł jest natywny). Bez zmian w `.32`.

## 2. Zachowanie

- **Ładowacz dziecka** (`native/child/pw_child.c`): `pw_child_syscall` — `syscall; jb 1f; ret; 1: mov $-1,%rax; ret` w tekście
  `pw_child.elf` (wejście jak w odgałęzieniach libkernel od instrukcji: `%rax` numer, `%rdi`, `%rsi`, `%rdx` argumenty; błąd
  → −1, errno nieustawiane — ntdll porównuje tylko z −1). Po znalezieniu eksportów ntdll (`at 8`) i przed wątkiem Wine (`at 10`)
  wywołuje `__wine_ps5_set_helper_syscall`, gdy ntdll go ma, i pisze `native WoW64: this loader's syscall instruction given to
  ntdll` (albo `not taken (ntdll from before Wine 1233)`).
- **ntdll** (Wine 1233, `pw_native_resolve_kernel`): najpierw wyszukiwanie 0883 jak dotąd (dla tytułu jedyna zmiana: wczesny
  `return` stał się warunkiem — to samo wywołanie). Potem, **tylko w procesie pomocniczym** (`ps5_children_role() ==
  PW_CHILDREN_CHILD`, czyli `WINE_PS5_SERVER_FD`): `pw_children_kernel_choose` — wynik 0883 wygrywa; inaczej, bez
  `PW_CHILD_NATIVE_WOW64=0`, z instrukcją od ładowacza i importem `sysarch` — dowód jak w 0883: `getpid` i `getppid` przez tę
  samą instrukcję dają dwa identyfikatory procesu (zamienione wywołania odpowiadają tylko prawdziwej instrukcji), surowe
  zapytanie `sigaction(SIGSEGV)` odpowiada 0. Dopiero wtedy `pw_native_kernel = { instrukcja ładowacza, import sysarch }`.
  Dalej bez zmian: sprawdzenie ramki sygnału (`SIGUSR2` z oznaczonym MXCSR, `PW_NATIVE_FRAME unverified` przy niezgodności),
  rejestracja dziewięciu procedur przez surowe wejścia, `caps` = 7 przy `cs 0x43`, `ds 0x3b`, xstate 7/320. `wow64native` w
  `process_init` czyta `caps`, ustawia `fs_set_proc` na `sysarch` i wchodzi do kodu 32-bitowego przez `0x33`; przy odmowie
  zostaje `wowprospero` (`wow64native.dll did not start …; using wowprospero.dll`, ścieżka z łatki 0614).
- **Przełącznik:** `PW_CHILD_NATIVE_WOW64=0` (dokładnie `0`) w środowisku gry — przekazywanym pomocnikom
  (`pw_children_env_drop` go nie usuwa; w aplikacji przez `[debug] env` profilu gry) — zostawia pomocnika na tłumaczu jak w
  `.31`. Wybór „tłumacz” CPU w profilu gry (`WINE_PS5_WOW64_CPU` nieustawione) dotyczy tytułu i pomocników razem.
- **LDT** — tylko informacja: `sysarch(I386_GET_LDT, {0, &deskryptor, 1})` raz w pomocniku; `wow64native` nie używa LDT
  (selektor 32-bitowy GDT `0x33`).

| Linia | Znaczenie |
| --- | --- |
| `pw_child <hash>: native WoW64: this loader's syscall instruction given to ntdll` | dziecko: instrukcja przekazana (`not taken (ntdll from before Wine 1233)` — stary ntdll) |
| `wine-ps5: helper native caps: syscall gadget <a> from <skąd>, sysarch <found\|missing>, ldt <ok\|refused errno <e>\|not asked>, frame <ok\|unverified\|not tried>, caps <c>` | ntdll pomocnika (Wine 1233): `from the child loader` (oczekiwane), `from libkernel (as the title)` (0883 jednak znalazł), `from nowhere (<dlaczego>)`: `PW_CHILD_NATIVE_WOW64=0`, `the loader gave none`, `no sysarch`, `getpid/getppid did not come back`, `the raw sigaction query failed`; `caps 0x7` = `wow64native` może ruszyć |
| `wine-ps5: helper process: native WoW64 caps <c>: libkernel syscall <0\|1>, sysarch <0\|1>, …` | jak w `.31` (zostaje); przy sukcesie `caps 0x7: libkernel syscall 1, sysarch 1` |
| `wine-ps5: helper process: wow64native asked for native caps (version 1): <c>, it needs 0x7` | jak w `.31`; przy sukcesie `0x7` |
| `wow64native initialized: cs32=0033 ss32=003b cs64=0043 avx=1` | `wow64native` (bez zmian): w pomocniku jak w tytule — **cel `.32`** |

**Gwarancja dla zwykłych gier (bez „Procesy pomocnicze”) i dla tytułu:** nowa ścieżka działa tylko przy
`ps5_children_role() == PW_CHILDREN_CHILD` (zmienna `WINE_PS5_SERVER_FD`, którą ustawia tylko ładowacz dziecka; test hosta
`test_pw_children_kernel`: bez roli pomocnika — także gdy ładowacz coś przekazał — wynik `not a helper` i zero wywołań), a w
tytule kolejność i wywołania wyszukiwania 0883 są te same (jedyna zmiana: `if (…) return;` → `if (!…) resolve(…)`; zapis wyniku
sprawdzenia ramki do zmiennej, którą czyta tylko linia pomocnika). Eksportu `__wine_ps5_set_helper_syscall` tytuł nie wywołuje.
Poza konsolą: wszystko pod `__PROSPERO__`; `unifdef -U__PROSPERO__` `signal_x86_64.c` przed i po łatce 1233 daje identyczny
plik (sprawdzone 2026-11-18). `pw_child.elf` działa tylko z „Procesy pomocnicze”.

Bez nowej możliwości (29 jak `.31`); aplikacja 1.2.6 działa z `.32` jak z `.31`.

## 3. Testy

- Testy hosta forka: nowy `test_pw_children_kernel` (sztuczne jądro: wynik 0883 wygrywa dla każdego, bez roli pomocnika nic
  nie jest wywoływane, przełącznik tylko jako dokładnie `0`, brak instrukcji/`sysarch`, dowód — zamienione identyfikatory,
  odmowa `sigaction` także jako dodatni errno surowego wywołania SDK — format linii, ucięcie w krótkim buforze, układ
  `i386_ldt_args`) — clang na Macu z ASan/UBSan, clang-18 i gcc z ASan/UBSan w obrazie `ps5steam-runtime-wineps5:2`, OK;
  `test_pw_children_rules` — OK. Budowa Wine uruchamia `test_pw_children_kernel` i sprawdza napis linii, przełącznik i eksport
  w `ntdll.prx`.
- `signal_x86_64.o` z łatką 1233 skompilowany kompilatorem PS5 w kopii woluminu Wine: te same dwa ostrzeżenia co przed łatką
  (`thread_data`, `fs32_sel`), żadnych nowych; `pw_child.c` skompilowany kompilatorem payloadu z `-Wall -Wextra -Werror`
  (deasemblacja: `syscall; jb; ret; mov $-1,%rax; ret`); `fork.py check --wine`: 101 łatek, każda się nakłada.
- `tests/test_runtime32.py` (12 testów): zamek, treść łatki (ładowacz, reguły, Wine 1233: tylko pomocnik, wyszukiwanie
  tytułu to samo wywołanie), testy hosta pod ASan/UBSan, dokumentacja, pakiet.
- Wyniki: wszystkie `tests/test_runtime*.py` — 621 OK (7 pominiętych); `tests.test_runtime_bump`, `tests.test_fork_tool`,
  `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

Budowy: jeden przebieg (bez porównania powtarzalności) — `wine-ps5` raz (po próbie zatrzymanej na teście, niżej); `title`,
`template-overlay` i `package` raz na każdą wersję łatki 0102 (dwie, niżej).

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.32.zip` | `e041e7bf5a91431bf6f8c54558490bf6cc1bbb23c1a49b35e12f2c5a1b20211e` | 374 263 590 B, 2476 plików (+ źródło łatki 0102) |
| manifest `ps5steam-runtime.json` | `3f9616702b7ff830563747592bb1473bf049ca91ba8f95099f487147afc591d8` | 494 003 B, 29 możliwości, jak `.31` |
| `package.json` | `500df05e2674f1bc42374bb41cb49fabca3f5cc8fe85dcc8c45da9cb80ae1ec4` | 21 123 B |
| `eboot.bin` tytułu | `e7b1e84bf9508bda56e6cf47ddf80ccaaff2e9cdd8a9a79ac160a5234d0967a9` | 327 119 B, fork 0001–0102, build id `c02a3e74fb37bf257e97a8ac786c0334facb8fc7` |
| `pw_child.elf` | `d9f18517206b0f2f171b02e47f34304c7dd79cd102379346d26476b08b7648a5` | 205 816 B (`.31`: 205 776 B, `72a781c3…`); przypięte jako `fork.child_loader_sha256` |
| `ntdll.prx` | `024444efd225e586ca473ec04bdbab878308f94569ebfa6321cb0d7669939462` | 878 930 B (`.31`: 877 426 B, `1966f621…`); Wine 276 łatek, seria `10526efbdb59d07fcf068e3bb2d133079826cacae7a65bf13b9373a56c9b52ec` |
| `ntdll.prx.elf` | `5398321565be098f97360e444e5e1cfb8ba7fdd883ae832990c16b6295dd9354` | 1 003 068 B (`.31`: 1 002 868 B, `33702503…`); pozostałe 156 modułów Wine = `.31` (także `wineserver.prx` `aa27f657…`) |
| szablon `ps5steam-template-0.2.0-ps5steam.32.zip` | `0dd86dbd57b638659563fb34098ce5e49b5d475096106cf4a01ddeb22d19fef4` | 1932 plików, jak `.31` poza wersją |
| `template.json` | `e63d1983910f9453444b6155f963a77ee8dcb728508861b78104e435011a5771` | 335 128 B |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.32.json` (= `UPSTREAM.json`) | `210c6a8b41c59874584fc673f8f0feeb9425235799bbe1be80c51ca9088b2b3b` | 286 435 B, w `.toolchain/runtime/package/0.2.0-ps5steam.32/` |

`runtime_build.py verify` OK. Pierwsza próba `wine-ps5` zatrzymała się przed kompilacją na teście forka `tests/test_build_wine_ps5.py`
(nie znał nowego nagłówka `pw_children_kernel.h`; test uzupełniony w łatce 0102, zamek z nowym sha łatki); druga przeszła — to nie
było porównanie powtarzalności. Potem test forka `tests/test_build_host_wine_staging.py` (przez `tests/test_runtime23.py`) wykazał,
że `tools/build_host_wine.sh` nie umieszcza nowego nagłówka: dopisany w łatce 0102 (nagłówek jest w bloku `__PROSPERO__`, budowy
hosta nie zmienia), więc `unpin`, drugi raz `title`, `template-overlay` i `package` z nową łatką 0102 (to też nie porównanie
powtarzalności: `pw_child.elf`, szablon i moduły Wine wyszły te same, `eboot.bin` ma nowy build id); `wine-ps5` nie był powtarzany —
żaden plik budowy Wine się nie zmienił (`build_host_wine.sh` służy budowie hosta szablonu). Folder do ręcznego wgrania: `dist/console-upload-runtime32` (zmiana nazwy katalogu szablonu `.31` →
`.32` + 7 plików: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, manifest, źródło łatki 0102, `template.json`;
`upload.json` `25848e839842b49aa18f97999a6ed47e48e100cc3cb6a5ada970c058eba6807e`).

## 5. Próba na konsoli i wycofanie

1. Antstream Arcade z „Procesy pomocnicze” (`PW_CHILDREN=1`), w grze chwila, potem zamknięcie. W `session-N.log` dla renderera
   (`PW_CHILD <pid>:`):
   - `native WoW64: this loader's syscall instruction given to ntdll`;
   - `wine-ps5: helper native caps: syscall gadget 0x2… from the child loader, sysarch found, ldt …, frame ok, caps 0x7` —
     **cel**; `frame unverified` = ramka sygnału w nośniku elfldr inna niż w tytule (zgłosić linię `PW_NATIVE_FRAME unverified`);
     `from nowhere (getpid/getppid did not come back)` albo `(the raw sigaction query failed)` = jądro nie przyjmuje `syscall` z
     tekstu ładowacza;
   - `wow64native asked for native caps (version 1): 0x7` i **`wow64native initialized: cs32=0033 …`** w linii `PW_CHILD`;
     brak `wow64native.dll did not start`;
   - czy renderer dalej staje (`PW_CHILDREN idle pid=… last_request_s=…`) i czy znikają linie `came back replaced`
     (to linie `wowprospero`);
   - nowe awarie pomocnika po starcie kodu 32-bitowego (`PW_CHILD … fault`, `exit status`) — wtedy próba 2;
   - na końcu jak w `.31` `PW_CHILDREN stop before exit: … left=0`.
2. Jeśli renderer z natywnym WoW64 pada: ta sama sesja z `PW_CHILD_NATIVE_WOW64=0` w `[debug] env` profilu gry (tytuł natywnie,
   pomocnicy na tłumaczu jak w `.31`).
3. Dowolna gra bez „Procesy pomocnicze” (najlepiej 32-bitowa): start i gra jak w `.31`, w logu tytułu `wow64native initialized`
   jak dotąd, brak linii `helper native caps`.

**Co zostaje (poza zakresem `.32`):** dlaczego renderer staje (jeśli nie przez tłumacza); pamięć wykonywalna dla kodu JIT V8 w
natywnym trybie pomocnika (strony anonimowe `PAGE_EXECUTE_*` w procesie z elfldr — 64-bitowe moduły PE pomocnika już działają
natywnie, kod 32-bitowy jeszcze nie był tam wykonywany); sygnał na wątku ładowacza bez stosu alternatywnego Wine (jak w tytule
dla jego własnych wątków).

Wycofanie do `.31` przez zamek (aplikacja 1.2.6 działa z `.31` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.31/UPSTREAM-0.2.0-ps5steam.31.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.31/UPSTREAM-0.2.0-ps5steam.31.json
```
