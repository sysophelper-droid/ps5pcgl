# Runtime `0.2.0-ps5steam.30` — log, pamięć i nazwy procesów pomocniczych (C39)

[English version](en/RUNTIME_30.md)

Stan: 2026-11-17 (**zbudowane, niewgrane**). Wcześniej: `0.2.0-ps5steam.29` ([RUNTIME_29.md](RUNTIME_29.md)). Zmieniają się
**`pw_child.elf`** (ładowacz programów uruchamianych przez grę), **`eboot.bin`** tytułu (filtr wyjścia dzieci, linia
podsumowania, odpowiedzi na zapytania o nazwy) i z modułów Wine tylko **`ntdll.prx`** z **`ntdll.prx.elf`** (łatka Wine 1231 i
zapas pamięci elastycznej w `pw_wine_dmem`; seria 274 łatki). Pozostałe moduły Wine, RADV, DXVK, VKD3D-Proton i szablon
prefiksu (poza wersją w `template.json`) są bajt w bajt jak w `.29`. **Żaden nowy plik** nie trafia do pakietu (poza źródłem
łatki 0100).

| Łatka | Co |
| --- | --- |
| fork **0100** | log dziecka: własne linie ładowacza zawsze, powtórki zwinięte, pierwsze 2500 linii od razu, ostatnie 1500 na końcu, zawsze linia `PW_CHILDREN summary`; dziecko może wyjść poza plaster tytułu do `PW_CHILD_DMEM_LIMIT_MIB` (1024 MiB), potem zapas pamięci elastycznej Wine w procesie pomocniczym (`WINE_PS5_HELPER_FLEX_MIB`, 256 MiB); 7 funkcji libSceNet z `ws2_32.prx` po NID w ładowaczu — zapytania o nazwy rozwiązuje tytuł; `exit`/`_exit` mówią status |
| Wine **1231** (w forku 0100) | w procesie pomocniczym obszar wysoki `PW_CHILD_HIGH_RESERVE_GB` (64 GiB zamiast 512), po odmowie pamięci bez szukania w kolejnym kawałku zakresu, z odmów adresu w jednym szukaniu logowane pierwsze 8 (pierwsza z rozmiarem, statusem i errno), reszta liczona; tytuł bez zmian |

## 1. Dlaczego

Próba na konsoli 2026-11-17 (runtime `.29`, Antstream Arcade z „Procesy pomocnicze” = `PW_CHILDREN=1`; procesy pomocnicze CEF
to programy 32-bitowe, WoW64). Rezerwa tytułu zadziałała (`children direct reserve gave 384 MiB to a start`), dziecko:
`memory budget: flexible 8080 MiB free, direct reserve 384 MiB … (start)`, `direct memory 12288 MiB, largest free block 360 MiB
(status 0)`. Dziecko 1387: ntdll i `wow64native`/`win32u`/`wowprospero` w przestrzeni użytkownika, WoW64 uruchamia
`AntstreamArcade.exe` (podproces CEF): `libcef.dll`, `chrome_elf.dll`, EOSSDK, ffmpeg, OpenSSL, `d3d11`/`dxgi` (DXVK),
`opengl32`/`wined3d`; moduły `libfreetype`, `secur32`, `libgnutls`, `crypt32`, `dwrite`, `opengl32` ze statusem 0;
`wine-ps5: headless helper process: no Vulkan, no display of its own`; kod Chromium działa (`Shutdown handler: initalize`). Potem:

```
memory budget: flexible 8080 MiB free, direct reserve 384 MiB, used 378 MiB, refusals 1 (first refusal)
memory budget: peak 378 MiB, 236 allocations, 29 releases, 1 over the cap, 0 GPU mappings refused (first refusal)
wine-ps5: direct memory allocate refused: address 0, 6553600 bytes, protection 0, status 0x8002000c, largest free block 5 MiB (refusal 1)
023c:err:virtual:map_free_area helper process: the search for 640000 bytes ends after 0 refused addresses, memory refused
023c:err:virtual:anon_mmap_tryfixed reservation refused for 8000000000-8000640000, which no mapping holds (query 0)
```

i 1024 kolejnych `reservation refused` co 64 KiB (`…ends after 1024 refused addresses`), dla każdej następnej alokacji to samo
(wątek 0240 aż do końca wyjścia). Dzieci kończą się `how=output-closed after_s=1..3 lines=4000 dropped=1829..5908` — koniec
wyjścia każdego dziecka przepadł za limitem 4000 linii. `ws2_32.prx` w dziecku: 7 nierozwiązanych importów (`Nlev7Lg8k3A`,
`dgJBaeJnGpo`, `C4UgDHHPvdw`, `Nd91WaWmG2w` i 3 kolejne poza listą). Na ekranie nic nowego.

Analiza:

- **Pamięć.** 378 z 384 MiB plastra w trzy sekundy: plaster jest za mały dla CEF, a limit był twardy, choć pula aplikacji ma
  gigabajty wolne. PS5_MihawkOS daje swoim procesom pomocniczym całą pulę (`ee6f530` `native/proton_payload_child.c`,
  `payload_allocate_direct`, bez limitu). „8080 MiB free” pamięci elastycznej to nie jest budżet: MihawkOS zmierzył, że pamięć
  elastyczna payloadu to pula systemowa, wspólna z procesami konsoli (`docs/FLEXIBLE_MEMORY.md`: ok. 1 GiB na Pro, jądro
  przycina inne procesy od ~780 MiB; `sceKernelAvailableFlexibleMemorySize` w payloadzie podaje ~8 GiB). Dlatego pamięć
  bezpośrednia zostaje pierwsza (jak u MihawkOS: „helpers that keep all data in direct memory”), a elastyczna jest zapasem z
  limitem — odwrotnie niż „najpierw elastyczna”, świadomie.
- **Przestrzeń adresowa.** Odmowy pod `0x8000000000` to **nie** mniejsza przestrzeń użytkownika payloadu: ntdll rezerwuje
  `0x1000000000` + 512 GiB (do `0x9000000000`), a `which no mapping holds` to jego własna rezerwacja. Po odmowie pamięci
  łatka 1230 kończyła szukanie w kawałku poniżej regionu GPU, a `ps5_map_free_area` zaczynała od nowa kawałek nad nim
  (`0x8000000000`) — 1024 odmowy więcej. MihawkOS używa w payloadach tego samego obszaru wysokiego (łatka 2421 „as large as the
  kernel grants”, jego `tests/guest-address-space-probe.c` sprawdza do `0xfc00000000`), więc mniejszy obszar w procesie
  pomocniczym to nasz wybór (32-bitowy program WoW64 ma pamięć poniżej 4 GiB), nie przeniesienie.
- **Sieć.** 7 NID-ów to `sceNetInit` (`Nlev7Lg8k3A`), `sceNetPoolCreate` (`dgJBaeJnGpo`), `sceNetPoolDestroy` (`K7RlrTkI-mw`),
  `sceNetResolverCreate` (`C4UgDHHPvdw`), `sceNetResolverDestroy` (`kJlYH5uMAWI`), `sceNetResolverStartNtoa` (`Nd91WaWmG2w`),
  `sceNetResolverStartNtoa6` (`zl35YNs9jnI`) — wszystkie z biblioteki `libSceNet` tablicy importów `ws2_32.prx` (wspólna litera
  biblioteki `#C#D`; NID-y liczone funkcją `nid()` testu) — resolver konsoli, o który Winsock pyta o każdą nazwę z kropką
  (`wine/ps5/pw_ws2_32_libc.c`). Proces z elfldr ma na liście modułów tylko nośnik (`at 120: modules 1`), więc nie ma
  libSceNet; pierwsze zapytanie o nazwę wywołałoby zaślepkę, która kończy proces. MihawkOS: ładowanie libSceNet w procesie
  pomocniczym przy drugim pomocniku położyło wątki tytułu (`docs/history/2026-10-07/docs/WINDOWS_PROCESSES.md`, „The network:
  names and TLS”), więc tam o nazwy pyta tytuł — tak robimy też tutaj.

## 2. Zachowanie

- **Log dziecka w tytule** (`wine/ps5/children/pw_children_log.h`, czyste, test hosta `test_pw_children_log`;
  `native/pw_children_run.c`):
  - własne linie ładowacza (`pw_child <hash>: …`, `pw_prx_elf: …`) zawsze, od razu;
  - powtórki: linia o tym samym wzorcu co poprzednia (każdy ciąg cyfr szesnastkowych z cyfrą dziesiętną → jedno `#`) jest
    pokazana 3 razy z rzędu, reszta serii liczona i podana jedną linią `... the line before repeated <n> more times`;
  - pierwsze 2500 pozostałych linii od razu, potem pierścień ostatnich 1500, wypisany po końcu wyjścia (po 100 linii z
    przerwą 20 ms, żeby zapis logu nadążył); co wypadło z pierścienia, liczone jako `dropped`;
  - **zawsze** na końcu linia podsumowania (niżej), także gdy proces skończył się sygnałem albo nieudanym krokiem.
- **Pamięć dziecka** (`wine/ps5/children/pw_children_dmem.h`, `native/child/pw_child_dmem_ps5.c`): plaster od tytułu zostaje tym,
  co tytuł trzyma w rezerwie; dziecko może pójść dalej z puli (bez rezerwy) do limitu `PW_CHILD_DMEM_LIMIT_MIB` ze środowiska gry
  (tylko cyfry; brak lub coś innego = 1024; `0` = sam plaster jak w `.29`; inne przycięte do 64–4096; nigdy mniej niż plaster).
  `sceKernelAvailableDirectMemorySize` w dziecku podaje resztę limitu.
- **Zapas pamięci elastycznej Wine** (`wine/ps5/pw_wine_dmem.{c,h}`, `pw_wine_dmem_ps5.c`): opcjonalna operacja `fallback`; w
  procesie pomocniczym (`WINE_PS5_SERVER_FD` ustawione), gdy pamięć bezpośrednia zakresu zostanie odmówiona, zakres dostaje
  zwykłą pamięć (mapowanie stałe odczyt-zapis na rezerwacji, potem ochrona) do `WINE_PS5_HELPER_FLEX_MIB` (tylko cyfry; brak lub
  coś innego = 256; `0` = brak; najwyżej 1024). Jej przebiegi (`PW_WINE_DMEM_FLEXIBLE`) są liczone i zwalniane jak reszta;
  `__wine_ps5_fallback_stats` (nowy eksport `ntdll.prx`) podaje liczniki. W tytule operacja odmawia od razu (limit 0).
- **Sterta ntdll w dziecku**: `WINE_PS5_HEAP_HEADROOM_MB=64` (było 0), chyba że środowisko gry ma tę zmienną: sterta przelewa się
  do pamięci elastycznej (`WINE_PS5_HEAP_SPILL_MB`, 128 MiB) zanim limit się skończy, a ostatnie 64 MiB zostają dla zatwierdzeń
  Wine.
- **Nazwy** (`native/child/pw_child_net_ps5.{c,h}`, ramki `PW_CHILDREN_RESOLVE`/`PW_CHILDREN_RESOLVED` w
  `pw_children_wire.h`): 7 funkcji libSceNet po NID z ładowacza przestrzeni użytkownika; init, pule i resolvery to księgowość,
  zapytanie (`StartNtoa`/`StartNtoa6`) idzie ramką do tytułu i czeka na odpowiedź (najwyżej 40 s, 8 naraz). Tytuł
  (`native/pw_children_run.c`, `pw_children_ps5.c`) pyta własnego resolvera w osobnym wątku (5 s, 2 powtórzenia, pula i resolver
  na pytanie — jak Winsock tytułu; najwyżej 8 naraz, ponad to odmowa) i odpowiada tylko programowi, który pytał, jeśli dalej
  działa. **Nazwy nigdy nie trafiają do logu**; liczniki w podsumowaniu i w końcowych liniach dziecka.
- **Koniec programu** (`native/child/pw_child.c`): `exit` (`uMei1W9uyNo`) i `_exit` (`6Z83sYWFlA8`) modułów z ładowacza idą
  przez ładowacz: linia `exit status <n> (exit|_exit)`, potem końcowe linie `memory budget` (raz).
- **Wine 1231** (`dlls/ntdll/unix/virtual.c`, reguły w `pw_children_rules.h`, test hosta `test_pw_children_rules`): w procesie
  pomocniczym obszar wysoki `PW_CHILD_HIGH_RESERVE_GB` (tylko cyfry 1–512, inaczej 64; `PW_PS5_HIGH_RESERVE_GB` zostaje dla
  tytułu) — kończy się pod regionem GPU, więc nic nie jest rezerwowane nad nim; szukanie po odmowie pamięci nie przechodzi do
  następnego kawałka zakresu; z odmów adresu w jednym szukaniu pierwsza z rozmiarem, statusem i errno, potem tylko 8, a
  szukanie, które znajdzie miejsce po większej liczbie odmów, mówi to.

**Gwarancja dla zwykłych gier (bez „Procesy pomocnicze”):** cały nowy kod tytułu działa w `pw_children_run` (filtr wyjścia,
podsumowanie, odpowiedzi na `RESOLVE`), którego `pw_children_ps5_start` bez `PW_CHILDREN=1` nie uruchamia — jak w `.29`. W Wine:
reguły zwracają dla ról `OFF` i `TITLE` „bez zmian” (`pw_children_high_reserve_gb` 0, `pw_children_refusal_logged` 1,
`pw_children_flex_mib` 0; test hosta dla obu ról), zatrzymanie z 1230 (od którego zależy nowe przerwanie pętli w
`ps5_map_free_area`) dla tytułu nigdy nie zachodzi, a operacja `fallback` w tytule odmawia od razu — ta sama ścieżka odmowy co
w `.29`. Poza konsolą nic się nie zmienia: `unifdef -U__PROSPERO__` pliku `virtual.c` przed i po łatce 1231 daje identyczny
plik (sprawdzone 2026-11-17).

| Linia | Znaczenie |
| --- | --- |
| `PW_CHILD <pid>: ... the line before repeated <n> more times` | tytuł: seria linii o jednym wzorcu zwinięta |
| `PW_CHILD <pid>: ... past the first <k> lines: <d> left out, the last <t> follow` | tytuł: po końcu wyjścia, przed pierścieniem ostatnich linii |
| `PW_CHILDREN summary pid=<p> program=<hash> end=<exit n\|_exit n\|signal n\|failed-<krok>\|unresolved-import\|unknown> last_at=<n> budget_end=<0\|1> lines=<n> shown=<n> folded=<n> tail=<n> dropped=<n> names=<n> names_failed=<n>` | tytuł: zawsze po wyjściu programu |
| `exit status <n> (exit\|_exit)` | dziecko: status końca |
| `memory budget: limit <l> MiB, <a> allocations past the slice; Wine flexible fallback <f> MiB (peak <p>), <m> maps, <r> refused; heap direct <h> MiB, spilled <s> MiB; names <q> asked, <o> answered (<kiedy>)` | dziecko: trzecia linia budżetu (`start`, `first refusal`, `failed`, `end`; −1 = nieczytelne) |
| `libSceNet <funkcja> (<NID>): this loader's, names go to the title` | dziecko: pierwsze rozwiązanie każdego NID-u libSceNet |
| `heap headroom 64 MiB` / `from the environment` | dziecko: zapas sterty ntdll |
| `wine-ps5: helper process: direct memory refused, flexible memory instead (WINE_PS5_HELPER_FLEX_MIB <n> MiB)` | Wine: pierwsze użycie zapasu |
| `wine-ps5: helper process: flexible fallback full, direct memory refused (WINE_PS5_HELPER_FLEX_MIB <n> MiB)` | Wine: pierwsza odmowa zapasu |
| `err:virtual:anon_mmap_tryfixed helper process: a search for <rozmiar> bytes: reservation refused at <adres>, status <s>, errno <e>; the first 8 of this search are logged` | Wine 1231: pierwsza odmowa adresu w szukaniu |
| `err:virtual:try_map_free_area helper process: the search for <rozmiar> bytes found room at <adres> after <n> refused addresses (the first 8 logged)` | Wine 1231 |
| `wine-ps5: address space: … high area 1000000000 +64 GiB (asked 64 GiB, a helper process's) …` | Wine 1231: obszar wysoki procesu pomocniczego |

Bez nowej możliwości (29 jak `.29`); aplikacja 1.2.3 działa z `.30` jak z `.29`.

## 3. Testy

- Testy hosta forka (clang-18 w obrazie `ps5steam-runtime-wineps5:2`, czyste także ASan/UBSan clangiem na Macu, a
  `test_pw_children_run` i `test_pw_wine_dmem` gcc z ASan/UBSan w obrazie): nowy `test_pw_children_log` (wzorce, zwijanie, 2500 +
  pierścień 1500, notatki końca), `test_pw_children_rules` z `test_helper_memory` (obszar wysoki, logowane odmowy, zapas — tytuł
  i proces bez roli bez zmian), `test_pw_children_dmem` z `test_limit` (378 MiB + 6,25 MiB przechodzi), `test_pw_children_wire`
  z `test_resolve`, `test_pw_wine_dmem` z `test_fallback` (zapas zerowany, liczony, łączony tylko z własnym rodzajem, zwalniany),
  `test_pw_children_run` (dwie nazwy przez resolver tytułu, nazwy nie w logu, długie wyjście: `folded=297 tail=507 dropped=0`,
  `end=exit 0`), a w drzewie Wine (po `upstream-patches/`) także `test_pw_wine_dmem_ps5` i `test_pw_wine_dmem_sections` — OK.
  `test_pw_children_log` dopisany do testów hosta budowy tytułu i Wine; budowa Wine sprawdza napisy 1231, zapasu i eksport
  `__wine_ps5_fallback_stats` w `ntdll.prx`.
- `virtual.o` z łatką 1231 skompilowany kompilatorem PS5 w kopii woluminu Wine bez ostrzeżeń (z `-Wdeclaration-after-statement`);
  `fork.py check --wine`: 99 łatek, każda się nakłada (także po `upstream-patches/`).
- `tests/test_runtime30.py` (14 testów): zamek, treść łatki (log, limit i zapas, dziecko z NID-ami liczonymi w Pythonie,
  resolver tytułu, Wine 1231), testy hosta pod ASan/UBSan, dokumentacja, pakiet.
- Wyniki: wszystkie `tests/test_runtime*.py` — 595 OK (7 pominiętych; `test_runtime_build` przeniesiony na wzór „bieżące albo poprzednie” dla liczby łatek serii Wine); `tests.test_runtime_bump`, `tests.test_fork_tool`, `tests.test_runtime_deploy` — 59 OK; pełny `make test` nieuruchomiony.

## 4. Pakiet

Budowy: jeden przebieg (bez porównania powtarzalności) — `wine-ps5`, `title`, `template-overlay` i `package` po razie.

| Plik | SHA-256 | Uwagi |
| --- | --- | --- |
| `ps5steam-runtime-0.2.0-ps5steam.30.zip` | `5ab0bec6841b2cf32578f087ec9051afcf84020f7f687ade313a3679a2cd2033` | 374 209 497 B, 2474 pliki (+ źródło łatki 0100) |
| manifest `ps5steam-runtime.json` | `1128644ed79a705a867c85f67ed2f13983dae7e081e5edf662b00bde16af6ddb` | 493 282 B, 29 możliwości (jak `.29`) |
| `package.json` | `cac240b6b669952fb9e02799cba49b6d1b203270a37f2746a988413088fd950b` | 21 123 B |
| `eboot.bin` tytułu | `ca31374db0ef08ad4f991bbe8c5d4687866755f807bc8c5335a4f2f3e0c82a5f` | 317 279 B, fork 0001–0100, build id `c2a3e8bfa9693c873468c7663555628d26af1d54` |
| `pw_child.elf` | `4e345cfe7b61ae8779c48e9f7a97c901695f79886994b78f164d7fb6696914d7` | 205 656 B (`.29`: 187 728 B, `66f0456b…`); przypięte jako `fork.child_loader_sha256` |
| `ntdll.prx` | `e68f91f9ad781d84c69ccb8da66917be66ad91206b4be74270996d8ee87134bd` | 876 114 B (`.29`: 873 602 B, `4403f05c…`); Wine 274 łatki, seria `b052a35a1d8aa8295640561df141a0e63ae18b1861d8038315cdb0b68dd3d9bd` |
| `ntdll.prx.elf` | `61e56878a4578c490b35162b0c930ff79748d3436b11ef407e5275fce8249263` | 1 002 772 B (`.29`: 1 002 588 B, `730f61ff…`); pozostałe 156 modułów Wine = `.29` |
| szablon `ps5steam-template-0.2.0-ps5steam.30.zip` | `3636f284a4487106a25b7f0861c09d97273be7680eb54145d33dcbeff80803c5` | 1932 pliki, jak `.29` poza wersją |
| `template.json` | `bfbd08f75786fae824ac4dfaec13c9598886c2bcc43aac48c5f3ed6d35993981` | |
| kopia zamka `UPSTREAM-0.2.0-ps5steam.30.json` (= `UPSTREAM.json`) | `979763ec289359ed8bfe733a6f5dd4ae819294ba47d4d473be5e4d56496c010e` | 281 270 B, w `.toolchain/runtime/package/0.2.0-ps5steam.30/` |

`runtime_build.py verify` OK. Folder do ręcznego wgrania: `dist/console-upload-runtime30` (zmiana nazwy katalogu szablonu `.29` → `.30` + 7 plików: `eboot.bin`, `pw_child.elf`, `ntdll.prx`, `ntdll.prx.elf`, manifest, źródło łatki 0100, `template.json`; `upload.json` `b8d6365ea3ff287b74bb46f0f93030c8085e8bc4a9bf6e6cfc833b025db3382a`).

## 5. Próba na konsoli i wycofanie

1. Antstream Arcade z „Procesy pomocnicze” (`PW_CHILDREN=1`). W `session-N.log` dla każdego dziecka linia
   `PW_CHILDREN summary pid=… end=…` — ona mówi, jak program się skończył (`end=`, `last_at=`, `budget_end=1`); przed nią,
   gdy wyjście było długie, `... past the first 2500 lines` i ostatnie linie.
2. W dziecku: `wine-ps5: address space: … +64 GiB (asked 64 GiB, a helper process's)`, `heap headroom 64 MiB`,
   `memory budget: limit 1024 MiB …`; przy dużym zużyciu `allocations past the slice` > 0 **bez** odmowy przy 378 MiB; serii
   `reservation refused` najwyżej 8 na szukanie. `libSceNet sceNetInit (Nlev7Lg8k3A): this loader's, names go to the title` i
   `names <q> asked, <o> answered` w końcowym budżecie; w podsumowaniu tytułu `names=`/`names_failed=`.
3. Do odczytu, gdy coś zawiedzie: `Wine flexible fallback` > 0 (pula aplikacji też odmówiła) i `flexible fallback full`;
   `end=signal 11` z `last_at` (krok); `end=unresolved-import` (inna brakująca funkcja — linia `unresolved import … was called`);
   limit za mały → `PW_CHILD_DMEM_LIMIT_MIB=2048` w środowisku profilu.
4. Dowolna gra bez „Procesy pomocnicze”: start i gra jak w `.29` (brak linii `PW_CHILDREN`).

**Co zostaje (poza zakresem `.30`):** pamięć wykonywalna dla kodu PE w procesie z elfldr (MihawkOS: JIT); okno między oddaniem
plastra a alokacją dziecka; stosy wątków i sterta libc ładowacza dalej w pamięci elastycznej; nazwy tylko IPv4/IPv6 po jednym
adresie (jak Winsock tytułu); czy CEF po tych poprawkach coś narysuje — do sprawdzenia na konsoli.

Wycofanie do `.29` przez zamek (aplikacja 1.2.3 działa z `.29` — te same bity możliwości):

```
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --dry-run --lock .toolchain/runtime/package/0.2.0-ps5steam.29/UPSTREAM-0.2.0-ps5steam.29.json
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock .toolchain/runtime/package/0.2.0-ps5steam.29/UPSTREAM-0.2.0-ps5steam.29.json
```
