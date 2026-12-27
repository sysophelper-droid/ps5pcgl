# Artefakty runtime gier Windows — prospero-win, szablon prefiksu, gbe_fork, Lapy (WP-K)

[English version](en/RUNTIME_BUILD.md)

Stan 2026-10-25: tytuł forka, helper Lapy, DLL gbe_fork, pakiet runtime i szablon prefiksu
**zbudowane i sprawdzone na hoście** (szablon skopiowany kodem konsoli WP-F). Na PS5 nic
z tego jeszcze nie było uruchamiane — próby w RUNTIME_BUILD_VERIFICATION.md.

Aktualna wersja runtime: **`0.2.0-ps5steam.3`** — natywny DualSense: gra widzi kontroler jako
DualSense podłączony przez USB (`054c:0ce6`: touchpad, żyroskop i akcelerometr, przyciski PS,
pasek świetlny i adaptacyjne spusty, gdy gra nimi steruje) po `[input] mode = dualsense`.
Wydanie v0.2.0 + tytuł forka z łatkami 0001–0005 (nowe: 0004 = PC5 0004 „dualsense mode”, 0005 =
nasz pasek świetlny i efekty spustów) + moduły Wine przebudowane z v0.2.0 + #688 + łatek forka:
`ntdll.prx`, `xinput1_3.prx` i moduły PE `ntdll.dll`, `xinput1_3.dll` (i386, x86_64), `wow64win.dll`
(x86_64). Szczegóły: sekcja [DualSense](#dualsense-0200-ps5steam3-pc5-0004).
Log diagnostyczny Wine (`[debug] winedebug`, 2026-10-26) **nie wymaga nowej wersji**: to klucz samego tytułu od v0.2.0,
więc działa na `.3` bez zmian — decyzja **D16** niżej; `0.2.0-ps5steam.4` nie powstała.
Poprzednio **`0.2.0-ps5steam.2`** — jak `.1` (wydanie v0.2.0 + tytuł forka z
łatkami 0001–0003), ale z `ntdll.prx` przebudowanym z v0.2.0 + upstream `083d450` (#688,
„ntdll: report the PS5 title's memory budget”, łatka Wine 0603). Powód: Euro Truck Simulator 2
na konsoli kończył start komunikatem „Memory allocation failed”, bo Wine v0.2.0 raportował
546 MiB pamięci fizycznej i 0 MiB wolnej (sysctl BSD w piaskownicy tytułu zwraca zera).
Szczegóły: sekcja [Moduły Wine PS5](#moduły-wine-ps5-0200-ps5steam2-688).
Podstawa: PROSPERO_WIN_INTEGRATION.md (§2, §3, §7, §10.5, §12),
STEAM_CLOUD_STEAMSTUB_GBE.md §4, projekt DESIGN_E_G.md WP-K.

## Zakres

| Plik | Rola |
| --- | --- |
| `scripts/runtime_build.py` | jedno wejście: pobranie, weryfikacja, budowy w Dockerze, pakiet, status |
| `docker/runtime/Dockerfile.title`, `build-title.sh` | Linux (natywna architektura) — tytuł `PPSA99995` naszego forka i helper Lapy |
| `docker/runtime/Dockerfile.wine`, `build-template.sh` | Linux amd64 — `wineboot` i szablon prefiksu (oraz wariant `upstream`: Wine hosta przez `tools/build_host_wine.sh`) |
| `docker/runtime/Dockerfile.winecross`, `build-host-wine-cross.sh`, `build-host-dbt.sh`, `host-wine-no-fs32.patch` | Linux natywny (arm64) — Wine hosta kompilowane krzyżowo dla x86-64 + translator IA-32 (DBT) prospero-win (narzędzia budowy szablonu, nie wysyłane) |
| `docker/runtime/Dockerfile.wineps5`, `build-wine-ps5.sh` | Linux natywny (arm64) — moduły Wine PS5 (`*.prx` i zmienione moduły PE) skryptem `tools/build_wine_ps5.sh` prospero-win (v0.2.0 + łatki upstream + łatki forka, w tym zmiany skryptu z PC5 0004) |
| `docker/runtime/make_template.py` | postać „konsolowa” prefiksu po `wineboot` + eksport (manifest, zip) |
| `docker/runtime/runtime_manifest.py` | format manifestów i reguły parsera konsoli (wspólne dla hosta i kontenera) |
| `third_party/prospero-win/` | `UPSTREAM.json` (wszystkie przypięcia budowy), `LICENSE` (LGPL-2.1), `patches/*.patch` (fork tytułu), `upstream-patches/*.patch` (commity upstream po v0.2.0 do modułów Wine) |
| `third_party/gbe_fork/` | `UPSTREAM.json` (wydanie, sumy DLL), `LICENSE` (LGPL-3.0) |
| `tests/test_runtime_build.py`, `tests/fixtures/runtime_build/` | testy hosta (bez sieci i Dockera) |
| `.toolchain/runtime/` | pobrania i wyniki budów (nie w źródłach) |

Moduł nie dodaje żadnego `src/*.c` — nic z WP-K nie wchodzi do builda aplikacji.

## Polecenia

```sh
python3 scripts/runtime_build.py fetch                # pobrania z sumami → .toolchain/runtime/downloads/
python3 scripts/runtime_build.py verify               # locki, licencje, łatki, pobrania (--locks-only bez pobrań)
python3 scripts/runtime_build.py gbe                  # DLL gbe_fork → .toolchain/runtime/gbe/<tag>/ + gbe.json
python3 scripts/runtime_build.py title                # eboot.bin forka → title-build/title/ (≈ 1 min)
python3 scripts/runtime_build.py title --control      # v0.2.0 bez łatek, porównanie z eboot.bin wydania
python3 scripts/runtime_build.py lapy                 # helper dla PPSA99587 → .toolchain/runtime/lapy/PPSA99587/
python3 scripts/runtime_build.py template --detach    # Wine hosta + szablon (w tle, wznawialne)
python3 scripts/runtime_build.py template --wine-build upstream  # Wine budowane w amd64 (emulacja: wiele godzin)
python3 scripts/runtime_build.py wine-ps5             # PRX + PE: v0.2.0 + upstream-patches + patches → wine-ps5/patched/ (≈ 3 min)
python3 scripts/runtime_build.py wine-ps5 --control   # v0.2.0 bez łatek, porównanie modułów z wydaniem
python3 scripts/runtime_build.py template-retag       # szablon content_version pod wersją runtime (te same pliki)
python3 scripts/runtime_build.py components           # .4: Wine Mono (bez *-api), VKD3D-Proton, Microsoft.NET → components/ (.19: + czcionki Liberation, Python 3.14)
python3 scripts/runtime_build.py template-overlay     # .4: szablon content_version + komponenty + rejestry (bez wineboot; .19: + user.reg, opis `thin` — RUNTIME_19.md §0.6)
python3 scripts/runtime_build.py status               # postęp szablonu / wine-ps5 i sumy artefaktów (JSON)
python3 scripts/runtime_build.py package              # pakiet runtime → .toolchain/runtime/package/<wersja>/
python3 scripts/runtime_build.py upload-dir --since 0.2.0-ps5steam.2 --out dist/console-upload-runtime3  # zmiany do ręcznego wgrania
python3 scripts/runtime_build.py package --upstream   # to samo z eboot.bin wydania (bez możliwości forka)
python3 scripts/runtime_build.py manifest DIR --version V [--capability C]  # manifest dowolnego katalogu
python3 scripts/runtime_build.py bump [--version V] [--origin T] [--capability C] [--dry-run]  # następne wydanie w locku (niżej)
python3 scripts/runtime_build.py pin --derivation T --changed T [--dry-run]  # przypięcia z budów + kopia locka przy pakiecie
python3 scripts/runtime_build.py unpin [--dry-run]  # otwiera przypięcia bieżącego, niewgranego wydania do przebudowy (niżej)
python3 scripts/runtime_build.py publish            # wydanie GitHuba z pakietu in-title + przypięcie aplikacji (niżej)
```

Każda budowa najpierw wykonuje `verify`; budowy tytułu i Lapy są **powtarzalne bajt w bajt**
i ich wynik musi równać się sumie z `third_party/prospero-win/UPSTREAM.json` (inna suma =
inne wejścia: błąd z prośbą o świadomą aktualizację locka). Skrypty w kontenerach są
montowane z `docker/runtime` (tylko do odczytu), obrazy zawierają same narzędzia, źródła są
pobierane w kontenerze po identyfikatorze commita i sprawdzane (`git rev-parse`).

## Przypięcia

| Składnik | Wersja / commit | SHA-256 | Licencja |
| --- | --- | --- | --- |
| prospero-win (wydanie) | v0.2.0, `prospero-win-v0.2.0.zip` | `7585efc6…51626ca` (147 168 457 B) | LGPL-2.1-or-later (tytuł z boilerplate: GPL-3.0) |
| prospero-win (źródła forka) | tag v0.2.0 = `644e32e400c555e340d507383398c5d21b39b0b0` | patches: niżej | LGPL-2.1-or-later |
| ps5-native-app-boilerplate (foundation) | `9c0b994a048521af6fb84c73ded364504fe250e9` | `libc.prx` = `e6ff45d1…fb3ba0036` (odtworzony) | GPL-3.0-or-later |
| ps5-payload-sdk (tytuł) | v0.42 | `8cfbc7cd…23ec02da` | GPL-3.0 |
| ps5-payload-sdk (Lapy, `pw_child.elf`, payloady aplikacji) | `dfcd88c5b30c6afd60a8ee771e46fef23e6a6aa0`, firmware do 14.42 | — (git) | GPL-3.0 |
| zlib (narzędzie hosta foundation) | 1.3.2 | `bb329a0a…0119d16` | Zlib |
| Wine (Wine hosta, szablon) | `490f6d5dcbb2a5047345b8af88d114bbcaad69a8` + 88 łatek z `wine/patches` v0.2.0 | — (git) | LGPL-2.1-or-later |
| prospero-win (moduły Wine PS5) | v0.2.0 + `083d450b153f187ae38afb6639ae40cb70f23730` (#688) + łatki forka 0001–0005 → 92 łatki Wine (seria `5225538d…dcf10`) | łatka `fb91f4d6…bc9f62`; 7 modułów w `wine_ps5.modules_sha256` (np. `ntdll.prx` `73cff687…92080`) | LGPL-2.1-or-later |
| PC5 (źródło łatki 0004) | bornaradusin/PC5 v1.3.0 = `1109437a6d9df903f95bd497273189cb58f5e9d0`, `patches/prospero-win/0004` | plik upstream `66806bfc…dbd34`, nasza wersja `9f0fa06e…9d75a` | LGPL-2.1-or-later |
| ps5-native-app-boilerplate (PRX foundation, `exp/prx-module`) | `30597512539e7edfde079cbcaf4a626bc0a948c5` | — (git) | GPL-3.0-or-later (narzędzie budowy) |
| FreeType (wymagany przez `build_wine_ps5.sh`) | 2.13.3 | `05503506…63289` | FTL / GPL-2.0+ (nie wysyłany — `libfreetype.prx` z wydania) |
| DXVK (do szablonu) | 2.6.2-prospero2 | `c00c1cd7…f3c90` | Zlib |
| PS5-Lapy-JB-Daemon | v0.3.2-experimental = `b48b7d7236eca25c7b9dfd6c040c763ae05dde80` | wydanie `lapy.elf` `43fab6d8…93c647`; protokół `bb02c4aa…0f869` | MIT |
| gbe_fork | `release-2026_09_27` = `7103add7ca6ef3ef8353279219880068f2494fc8`, `emu-win-release-vs22.7z` | `300186c3…c11e85` | LGPL-3.0 |

Pełne sumy są w `third_party/prospero-win/UPSTREAM.json` i `third_party/gbe_fork/UPSTREAM.json`.
DXVK: przypięto `2.6.2-prospero2` (ostatnie wydanie z `pw_install.py` v0.2.0); `prospero3`
dodaje element HUD `menu`, którego v0.2.0 nie ma (decyzja D3).

## Fork prospero-win (łatki)

Łatki są stosowane w kolejności (`git am`, stała tożsamość i daty → stały `PW_BUILD_ID`) na
źródła v0.2.0; budowa tytułu daje `eboot.bin`. Od `.3` ta sama seria (po łatce upstream #688)
trafia też do budowy modułów Wine, bo PC5 0004 zmienia Wine (sekcja DualSense).

| Łatka | Pochodzenie | Możliwość w manifeście |
| --- | --- | --- |
| `0001-ps5steam-return-to-the-calling-title…` | własna (LGPL-2.1+) | `return`, `exit` |
| `0002-ps5steam-a-library-of-128-games` | własna, ta sama zmiana co część PC5 0001 | `library128` |
| `0003-PC5-the-sticks-directions-as-keys…` | PC5 v1.3.0 `1109437a` 0003 (LGPL-2.1+), bez fragmentu testu katalogu | `stick_keys` |
| `0004-PC5-dualsense-mode-the-controller-as-the-DualSense…` | PC5 v1.3.0 `1109437a` 0004 (LGPL-2.1+), przeniesiona na naszą serię: inny kontekst 4 fragmentów, dodane/usunięte linie bez zmian | `dualsense` |
| `0005-ps5steam-dualsense-mode-the-game-s-light-bar…` | własna (LGPL-2.1+) | `dualsense` |

**0001 — powrót do wywołującego.** Nowe słowa argv (zniekształcone są ignorowane, gra startuje):

| Słowo | Znaczenie |
| --- | --- |
| `return=<TITLEID>` (`^[A-Z]{4}[0-9]{5}$`) | po końcu gry (wyjście Wine, przekroczenie 5 s zamykania, błąd startu) albo przy nieznanym profilu tytuł uruchamia `TITLEID` z argv `from=prospero-win`, `session=<uuid>` (gdy był), `exit=unknown`, `reason=<wine-exit\|close-timeout\|start-failed\|refused>` |
| `session=<uuid>` (małe litery, 8-4-4-4-12) | identyfikator przebiegu; trafia do dziennika sesji linią `PW_WINE64 caller return=… session=… exit_after=…` |
| `exit=1` | po końcu gry tytuł zamyka się do ekranu głównego (`sceSystemServiceLoadExec("exit")`) — kafelek gry |

Mechanizm (`native/pw_title_return.c`, testowany na hoście): `sceLncUtilInitialize` +
`sceLncUtilLaunchApp` rozwiązywane przez `sceKernelDlsym` z modułu `0x80000010`
(`check_flag=0`), potem `sceSystemServiceLaunchApp` z `check_flag=1`; blok parametrów 32 B
(`_Static_assert` na przesunięcia 16/24); użytkownik z `sceUserServiceGetForegroundUser`;
akceptacja: górny bit 0 albo `0x80940010` (kolejka). Po akceptacji tytuł czeka do 5 s na
zamknięcie przez system, a potem sam wychodzi do ekranu głównego; gdy obie ścieżki odmówią —
też ekran główny (gracz otwiera PS5Steam). Bez nowych słów zachowanie jest identyczne z v0.2.0.
Jedyny nowy import statyczny: `sceSystemServiceLaunchApp` (porównanie `PW_DYNAMIC_IMPORTS.txt`).
`exit=` jest zawsze `unknown`: Wine nie przekazuje tytułowi kodu wyjścia gry; przyczynę niesie `reason=`.

**Nie przenosimy (na razie):** PC5 0005 Windows.Gaming.Input i PC5 0013 klawisze okienek
(powody: sekcja DualSense), PC5 0008 HUD na płaszczyźnie kursora (linkuje się do
`libvulkan.prx` RADV), `[display] menu` (upstream po v0.2.0, wymaga DXVK prospero3), poprawka
linkowania libkernel `ded61f6` (tylko gdy v0.2.0 zawiedzie na 13.60 — próba 49). Od `.3`
`mode = dualsense` działa (0004 + 0005) i manifest ogłasza `dualsense`.

## Tytuł PPSA99995 (Docker, `build-title.sh`)

Kontener Ubuntu 24.04 (przypięty digest) w natywnej architekturze (arm64 na Macu: kod PS5 to
wynik `clang-18 -target x86_64-sie-ps5`, niezależny od maszyny budującej). Foundation
`9c0b994` dostaje SDK v0.42 i zlib z naszych pobrań (sumy), `rebuild-libc.sh` odtwarza
`libc.prx` z sumą wydania, potem **niezmieniony** upstreamowy `tools/build_native.sh`
(`PW_FOUNDATION_READY=1`). Po budowie w tym samym kontenerze (Linux: `getdents`) przechodzą
testy forka: `test_pw_wine_launch`, `test_pw_title_return`, `test_pw_profile_catalog`,
`test_pw_wine_library`, `test_pw_game_profile`, `test_pw_wine_display`, `test_native_contract.py`,
`test_title_identity.py` (log: `title-build/title/host_tests.log`).

Wiarygodność środowiska (`title --control`): v0.2.0 bez łatek daje `eboot.bin` tej samej
długości co wydanie (141 897 B); różni się 822 B na stronach 4 KiB nr 0, 30, 31, 34 — kolejność
modułów w tablicy importów (`libkernel` vs `libSceLibcInternal`) i skróty, które ją obejmują.
Kod i dane są identyczne. Wynik forka: `eboot.bin` 147 337 B,
`49ae1f91e704f356cf42566590af98b5c95286cfd573171a773251efee248431`, `PW_BUILD_ID`
`49fde748650c55f25203eaea97d333bcc58fc895`, powtórzony bajt w bajt.

## Helper Lapy dla PPSA99587

`tools/build_owned_daemon.py --elf-helper --title PPSA99587` z Lapy `b48b7d7`, SDK `dfcd88c5`,
klient logów `native/ps5log` z prospero-win v0.2.0 (jak w Playden). Wynik:
`.toolchain/runtime/lapy/PPSA99587/lapy.elf` (155 856 B,
`ef448796a3c0f5526e6584b1991caf525665822d8c72dc5d494c27b7197bf736`, build ID
`b75ecb57…29d0`), `lapy-manifest.json` (tryb `elf-helper`, cecha `root_layout_probe_retry`,
`protocol_sha256` = `bb02c4aa…` jak w wydaniu i w `src/lapy_client.h`), `manifest.json`.
Kontrolnie zbudowany wariant `PPSA99995` ma inną sumę niż wydanie (`5d809952…` vs `43fab6d8…`,
155 032 vs 155 120 B): build ID helpera to skrót ścieżek wejść, a wydanie powstało w innym
środowisku — dlatego helper PPSA99587 wymaga próby na konsoli (`console_validated: false`).

## Szablon prefiksu (Docker, `build-template.sh`)

1. Pobranie prospero-win `644e32e` i Wine `490f6d5` (płytko, po commicie); kontrola, że
   `build_wine_ps5.sh` przypina ten sam `WINE_COMMIT`.
2. Wine hosta — dwa warianty (`--wine-build`, domyślnie `cross` na hoście arm64):
   - **`cross`** (sekcja „Wine hosta: kompilacja krzyżowa”) — w kontenerze natywnym, przed
     kontenerem amd64; `build-template.sh` dostaje `WINE_BUILD=cross` i tylko sprawdza znaczniki.
   - **`upstream`** — **niezmieniony** `tools/build_host_wine.sh` (88 łatek, WoW64 i386+x86_64,
     MinGW) w kontenerze amd64. Jego stała linia `configure` nie ma `--without-x`, więc obraz ma
     nagłówki Xlib. Na Macu M-serii to emulacja (Rosetta): ~3 600 obiektów w 74 min, całość
     wielogodzinna — dlatego wariant zapasowy (np. na hoście x86-64).
   Drzewa budowy są w woluminie `ps5steam-runtime-work` — ponowne uruchomienie kontynuuje `make`.
3. `make_template.py prefix` jako użytkownik Uniksa **`prospero`** (`wineboot --init`,
   `WINEARCH=win64`, bez Gecko/Mono, bez `winemenubuilder`, limit czasu 1 h), kontrola, że
   32-bitowy krok `wineboot` naprawdę przeszedł (`check_wow64`: `syswow64/{kernel32,ntdll,user32,msvcrt}.dll`,
   `rundll32.exe` i klucz `Wow6432Node\Microsoft\Windows\CurrentVersion` w `system.reg` — bez tego
   `wineboot` kończy się „sukcesem” z pustym `syswow64`), potem postać konsolowa jak w
   `pw_prefix.py push`: dowiązania poza prefiks → puste katalogi (plik → kopia), katalogi
   użytkownika (`AppData/Local/Temp`, `AppData/LocalLow`, `AppData/Roaming`, `Desktop`,
   `Documents`, `Saved Games`), `dosdevices/.pw-symlinks` = `c:\t../drive_c`, `z:\t/`
   (dowiązania usunięte — tytuł nie może ich tworzyć), CPU WoW64 w `system.reg` →
   `wowprospero.dll` + plik z wydania w `system32`, DXVK prospero2 w `system32`/`syswow64`
   **bez** nadpisania w rejestrze (DXVK włącza `dll_overrides … =n` profilu), puste katalogi
   z plikiem `.ps5steam-keep` (konsola kopiuje pliki), brak stempla `drive_c/.ps5steam-template`
   (pisze go `runtime_prefix_prepare` po pełnej kopii — inaczej przerwana kopia wyglądałaby na gotową).
4. `make_template.py export`: `template.json` (format niżej, `exec: false`, `dirs`),
   `<rodzina>-template-<wersja>.zip` z korzeniem `/data` (`<rodzina>/runtime/template/<wersja>/…`; rodzina `ps5pcgl` od
   `0.2.0-ps5pcgl.37`, `ps5steam` wcześniej — `runtime_manifest.template_zip_name`/`zip_root`),
   `files.txt`, `SHA256SUMS`, `path-report.json`, `PROVENANCE.txt` (wersje pakietów).

Wersja szablonu = wersja runtime (`0.2.0-ps5steam.1`), bo `runtime_prefix_prepare` porównuje
`template.json.version` z wersją, którą dostaje.

Wynik (2026-10-25, wariant `cross`): `ps5steam-template-0.2.0-ps5steam.1.zip`
(124 052 576 B, `3a0e7209c7fdf789cf592c052b69038f01c434a435fabfa0424c1f1e90a34468`), 1 856 plików,
165 katalogów, 350 854 281 B po rozpakowaniu; `system32` 809 plików, `syswow64` 850 (z DXVK x32),
`system.reg`: `Wow64\x86 = wowprospero.dll`, 7 618 linii `Wow6432Node`; użytkownicy `prospero` i
`Public`; `wowprospero.dll` = plik wydania (`1db0e288…f1a977c`). Szablon **nie jest powtarzalny
bajt w bajt** (`wineboot` zapisuje znaczniki czasu w rejestrze) — suma powyżej to odniesienie
(też w `UPSTREAM.json` `build.template`), nie przypięcie. Czas: `wineboot` + eksport ≈ 2 min.

Znany szum w logu: proces `winedevice.exe` hostujący `winebth.sys` (Bluetooth, sterownik nie
wstaje — `ZwLoadDriver … c00000e5`, tak samo bez Rosetty) kończy się asercją Rosetty
`xsave_header.xfeatures` w `rt_sigreturn` (obsługa wyjątku 64-bit). Nie wpływa na szablon:
usługa `winebth` jest w rejestrze, `winebus`/`wineusb` instalują się dalej, `check_wow64` przechodzi.

## Wine hosta: kompilacja krzyżowa (`build-host-wine-cross.sh`, `build-host-dbt.sh`)

Szablon musi napisać Wine tej samej rewizji i serii łatek co runtime, ale samo `wineboot` jest
krótkie — długa jest kompilacja. Dlatego kompilujemy Wine **na arm64 dla x86-64 Linux** (te same
kroki co `tools/build_host_wine.sh` v0.2.0: rewizja, seria z `build_wine_ps5.sh --check-patches`
po kolei, pliki Vulkan/zegara/wejścia, `--prefix=/usr --enable-archs=i386,x86_64 --disable-tests`,
instalacja ze `strip`), a wynik uruchamiamy w kontenerze amd64. Różnice wobec upstream, wszystkie
po stronie maszyny budującej:

- narzędzia Wine (`winebuild`, `widl`, `wrc`…) budowane natywnie, drzewo konfigurowane
  `--host=x86_64-linux-gnu --with-wine-tools=…`;
- strona uniksowa bez X11 i FreeType (`--without-x --without-freetype`, `PKG_CONFIG=false`, żeby
  nie wziąć bibliotek arm64) — `wineboot` działa bez ekranu; moduły PE (to, co trafia do
  `system32`/`syswow64` szablonu) są te same, brakuje tylko `winex11.drv`, którego konsola nie używa;
- ten sam MinGW (Ubuntu 24.04 `gcc-mingw-w64` 13) co obraz amd64; Ubuntu nie ma `g++-mingw-w64`
  w żadnym z obrazów, więc moduły C++17 są pomijane w obu wariantach jednakowo.

**Translator IA-32 (DBT) do `wineboot`.** Rosetta w Docker Desktop nie wykonuje kodu 32-bitowego
(krótki program: `lretq` do segmentu 0x23 → SIGSEGV; qemu-user 8.2 tak samo), a krok
`wineboot` „Wow64Install” to proces 32-bitowy `syswow64\rundll32.exe` — to on zapełnia `syswow64`
i 32-bitowy widok rejestru. Konsola ma ten sam problem i rozwiązuje go translatorem
`wowprospero` (prospero-win `wine/wowprospero`, `tools/pw_prefix.py`: „on the console 32-bit mode
is refused and prospero-win's DBT, wowprospero.dll, takes its place”). `build-host-dbt.sh` buduje
go dla Wine hosta dokładnie jak `tools/build_wowprospero.sh` (te same źródła i flagi, kompilatory
krzyżowe), kopiuje do `lib/wine/x86_64-{windows,unix}` i w `wine.inf` hosta ustawia
`[CurrentVersionWow64.ntamd64] HKLM\Software\Microsoft\Wow64\x86 = wowprospero.dll` — tę samą
wartość, którą ma prefiks konsolowy. Dzięki temu już pierwsze `wineboot --init` wykonuje krok
32-bitowy przez DBT.

Sam DBT nie wystarcza: uniksowa część `ntdll` Wine na Linuksie daje każdemu wątkowi WoW64
selektor `%fs` 32-bit przez `int $0x80` (`set_thread_area`/`modify_ldt`), czego Rosetta też nie
ma — proces 32-bitowy ginie przed pierwszą instrukcją PE (ustalone `strace` i wydrukami etapów
`signal_init_process`). `host-wine-no-fs32.patch` robi w `ntdll.so` hosta to samo, co łatka
prospero-win 0500 dla `__PROSPERO__`: brak selektora, DBT trzyma własną bazę FS. Zmienia się
wyłącznie biblioteka uniksowa `ntdll.so` (przebudowa ~4 s) — nic, co trafia do prefiksu. DBT jest wyłącznie narzędziem budowy: `system32/wowprospero.dll` szablonu
pochodzi z wydania v0.2.0 (wersja PS5), nic z `build-host-dbt.sh` nie jest wysyłane.

## Moduły Wine PS5 (0.2.0-ps5steam.2, #688)

**Problem.** Euro Truck Simulator 2 na konsoli przerywał start („Memory allocation failed” w logu
gry), bo Wine v0.2.0 podawał grze 546 MiB pamięci fizycznej i 0 MiB wolnej: w piaskownicy tytułu
`sysctl`/`sysconf(_SC_PHYS_PAGES)` FreeBSD zwracają zera, a Wine dokłada tylko stronę pliku wymiany.
Upstream naprawił to po v0.2.0 commitem `083d450` (#688, „ntdll: report the PS5 title's memory
budget”): łatka Wine **0603** (`dlls/ntdll/unix/system.c` `get_performance_info`, `virtual.c`
`virtual_get_system_info`, wszystko pod `#ifdef __PROSPERO__`) i funkcja
`__wine_ps5_memory_budget()` w `wine/ps5/pw_wine_dmem_ps5.c` (pula direct memory tytułu
`sceKernelGetDirectMemorySize` jako pamięć fizyczna, największy wolny blok
`sceKernelAvailableDirectMemorySize` jako dostępna, minimum 1 GiB, 4 GiB gdy pula = 0, plik
wymiany tej samej wielkości — bez rezerwacji; jednorazowy wpis w logu
`wine: memory N MiB, M MiB free, page file the same (sysctl …)`).

**Zakres zmiany (najmniejszy bezpieczny).** v0.2.0 + tylko ten commit — bez pozostałych 15
commitów upstream po v0.2.0 (menu, DXVK prospero3, kolejne łatki Wine). Commit nie zależy od
nich: stosuje się na czyste v0.2.0 (`git am`), seria Wine rośnie z 88 do 89 łatek (0603 zaraz po
0602), `build_wine_ps5.sh` już kompiluje `pw_wine_dmem_ps5.c` do `ntdll`, a obie funkcje kernela są
w `libkernel.so` SDK v0.42 (nie tylko `libkernel_sys`). Późniejsze zmiany w `build_wine_ps5.sh`
(`fcada1a` przebazowana foundation, łatki 0971–0973) dotyczą innych łatek. Zmienia się wyłącznie
**`ntdll.prx`**; tytuł (`eboot.bin` forka z 0001–0003), pozostałe PRX, moduły PE, `wowprospero`,
DXVK i gbe pozostają bajt w bajt jak w `0.2.0-ps5steam.1`.

**Budowa (`runtime_build.py wine-ps5`, `build-wine-ps5.sh`).** Kontener natywny (arm64,
`Dockerfile.wineps5`: clang/lld/llvm 18.1.3 Ubuntu 24.04, MinGW 13 do `configure` i kroku PE,
`unifdef`). Wejścia: SDK v0.42 i zlib z naszych pobrań, FreeType 2.13.3 (przypięty),
Wine `490f6d5` z gitlab.winehq.org, PRX foundation `30597512` (`exp/prx-module`; jej
`ps5-native-tool` kompilowany tak jak w `tools/build.sh` foundation), narzędzia Wine
(`winebuild`, `widl`…) budowane natywnie z niełatanego Wine (żadna łatka serii nie dotyka
`tools/` — skrypt to sprawdza). Drzewo prospero-win leży w katalogu, w którym upstream budował
wydanie (ścieżki `__FILE__` w `ntdll.prx` v0.2.0: `/home/manuel/…/main-console-build-r5`,
`UPSTREAM.json` `wine_ps5.upstream_root`), z domyślnym układem `.deps` skryptu; wolumin wariantu
jest montowany pod tą ścieżką. Potem **niezmieniony** `tools/build_wine_ps5.sh --source …
--host-tools … --prx-foundation …` (bez `--radv`/`--ps5vk-sdk` i bez GnuTLS — `libvulkan`,
`libgnutls`, `secur32` nie są budowane, wysyłamy tylko `ntdll.prx`). Kontener uruchamia prywatną
kopię skryptu (bash czyta skrypt w trakcie — edycja `docker/runtime` nie psuje trwającej budowy).
Czas: pierwsza budowa ≈ 4 min (narzędzia Wine ≈ 20 s, `build_wine_ps5.sh` ≈ 3 min, `-j8`),
kolejne ≈ 3 min. Wolumeny: `ps5steam-runtime-wineps5-deps` (wspólne wejścia),
`ps5steam-runtime-wineps5-patched` / `-control` (drzewa wariantów). Wynik:
`.toolchain/runtime/wine-ps5/<wariant>/` (`prx/*.prx`, `ntdll.shared.elf`, `report.json`
skryptu upstream, `compare.json` — każdy moduł względem wydania, `checks.txt`, `host-effect.txt`,
`host_tests.log`, `PROVENANCE.txt`, logi linkowania).

**Kontrola środowiska (`wine-ps5 --control`).** v0.2.0 bez łatki w tym samym kontenerze daje
`ntdll.prx` **identyczny bajt w bajt z wydaniem** (`abf33f75…71d56b`), tak samo `dwrite`,
`opengl32`, `wineps5`, `wineserver`, `winevulkan`, `wowprospero`, `ws2_32`, `xinput1_3`.
Różnią się tylko moduły, których nie wysyłamy: `win32u` (1 198 B przy tym samym rozmiarze),
`libfreetype` (124 B), `crypt32` (budowa bez GnuTLS). Zatem nowy `ntdll.prx` różni się od
wydania wyłącznie skutkiem #688.

**Wynik.** `ntdll.prx` 718 754 B (wydanie 717 714 B),
`9c6d95bf40161bbbdbe645a2774c4408d85c0011c11095bd7a740bdf466b93d5` — ten sam w dwóch przebiegach,
przypięty w `wine_ps5.modules_sha256` (inna suma = błąd). Kontrole w kontenerze (`checks.txt`):
w `ntdll.shared.elf` nowy eksport `T __wine_ps5_memory_budget` i dwa nowe importy
`sceKernelGetDirectMemorySize`, `sceKernelAvailableDirectMemorySize` (poza tym eksporty 766→767
i importy 173→175 identyczne z kontrolą, `NEEDED` bez zmian: `libkernel.sprx`,
`libSceLibcInternal.sprx`); w `ntdll.prx` napisy
`wine: memory %llu MiB, %llu MiB free, page file the same (sysctl %llu MiB, %llu MiB free)` i
`wine-ps5: direct memory %zu MiB, largest free block %zu MiB (status %#x)` (w kontrolnym brak);
raport upstream: 0 nierozwiązanych symboli, 0 importów tylko z `libkernel_sys`/WebKit, 0 surowych
`syscall`. Testy upstream z #688 w kontenerze: `test_pw_wine_dmem_ps5` (zaślepki kernela: odczyt
puli, błąd zapytania, zapas 4 GiB, minimum 1 GiB, limit do sumy) i `tests/test_build_wine_ps5.py`
(„wine memory status integration passed: physical pages, commit budget and memory load” — łatane
funkcje Wine + konwersja pól `MEMORYSTATUSEX` z `kernelbase`) — zaliczone.

**Szablon prefiksu — bez przebudowy (`template-retag`).** Konsola szuka szablonu w
`runtime/template/<wersja runtime>/` i wymaga `template.json.version` = wersja runtime, więc
`0.2.0-ps5steam.2` potrzebuje szablonu tej wersji. Jego treść się nie zmienia: `wineboot`
uruchamia Wine hosta (bez `__PROSPERO__`), a `unifdef -U__PROSPERO__` plików, które zmienia 0603,
daje po łatce tekst identyczny z v0.2.0 (`host-effect.txt`; różnią się tylko puste linie po
usuniętym bloku); moduły PE i DXVK są z tego samego wydania. `template-retag` bierze szablon
`build.template.content_version` (`0.2.0-ps5steam.1`, zip przypięty `3a0e7209…`), sprawdza każdy
plik względem jego `template.json` i zapisuje te same pliki pod nową wersją z nowym `template.json`
(`version`, `content_version`, `retag_reason`) — powtarzalnie:
`ps5steam-template-0.2.0-ps5steam.2.zip` `3c71fccd6dd25b2a64baf1b06a215ab196a717641aa69c0d295a92f7354d2b89`
(`build.template.zip_sha256`), `template.json` `4b4bc974…29bf1`. Gdyby przyszła łatka Wine
zmieniała coś poza `__PROSPERO__`, `build-wine-ps5.sh` ostrzega i szablon trzeba zbudować
(`runtime_build.py template`).

**Ręczne wgranie (`upload-dir`).** `python3 scripts/runtime_build.py upload-dir --since
0.2.0-ps5steam.1 --out dist/console-upload-runtime2` porównuje zipy pakietów i szablonów i
zapisuje tylko zmienione pliki pod ścieżkami konsoli (`data/…`, `ps5steam/` → `ps5steam-runtime/`
jak `runtime_deploy.console_name`), `UPLOAD.txt` (kroki) i `upload.json` (sumy, kolejność:
manifesty na końcu). Dla 0.2.0-ps5steam.1 → .2: zmiana nazwy katalogu szablonu
`/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.1` → `…/0.2.0-ps5steam.2` i 5 plików:
`ntdll.prx`, `ps5steam-runtime.json`, `ps5steam-source/SOURCE.txt`,
`ps5steam-source/upstream/0001-upstream-083d450-….patch`, `template.json` szablonu.
`--template full` (folder `dist/console-upload-runtime2-full-template`, 341 MB) wgrywa cały
szablon zamiast zmiany nazwy. Obie drogi sprawdzone kodem konsoli (weryfikacja). Pełna wysyłka
skryptem: `make deploy-runtime` (pakiet i szablon `0.2.0-ps5steam.2`, ~806 MB).

## DualSense (0.2.0-ps5steam.3, PC5 0004)

**Cel.** Gra ma widzieć kontroler jako DualSense, nie jako pad Xboxa: touchpad (dwa palce),
żyroskop i akcelerometr, przyciski PlayStation w podpowiedziach, a co gra wyśle z powrotem —
silniki, kolor paska świetlnego i efekty adaptacyjnych spustów — trafia do kontrolera.

**Źródło.** `bornaradusin/PC5` v1.3.0 (`1109437a6d9df903f95bd497273189cb58f5e9d0`, LGPL-2.1-or-later),
`patches/prospero-win/0004-PC5-dualsense-mode-the-controller-as-the-DualSense-a.patch`
(sha256 pliku upstream `66806bfc6490616dc23f287d562d3ca7aac812d1f8707768fff7642cec2dbd34`). Klon
badawczy traktowany jako dane: łatka przejrzana w całości (bez sieci, plików poza volatile kluczami
rejestru prefiksu, bez kodu PC5 spoza `#ifdef PW_PC5`). Na naszą serię (v0.2.0 + 0001–0003) nie
stosuje się wprost — PC5 0001/0002 zmieniają kontekst 4 fragmentów (`Makefile`,
`PUBLICATION_ALLOWLIST.txt`, `docs/WINE_PS5_BUILD.md`: wiersz łatki 0480; jeden fragment
`native/wine64_main.c`: impuls PC5). Przeniesiona ręcznie z autorem, datą i opisem PC5 (dopisek
`[PS5Steam: …]` o przeniesieniu); zbiór dodanych i usuniętych linii = PC5 0004 co do znaku
(porównanie linia po linii). Stosuje się na v0.2.0 + 0001–0003 i na v0.2.0 + #688 + 0001–0003.

**Co robi 0004.**

| Część | Zmiana |
| --- | --- |
| tytuł (`native/wine64_main.c`, `pw_pad_ps5.c`, `pw_wine_display.c`) | w `mode = dualsense`: `PW_DUALSENSE=1` w środowisku Wine, `scePadSetMotionSensorState(1)`, co klatkę cały stan pada (`pw_wine_set_dualsense`: przyciski, gałki, spusty, touchpad, ruch, czas), odbiór wyjścia gry (`pw_wine_dualsense_output`) — silniki zawsze, pasek/spusty tylko z kodem PC5 (`PW_PC5`) |
| zlew (`wine/ps5/pw_wine_sink.c`, w `ntdll.prx`) | stan DualSense i raporty wyjściowe gry pod osobnym zamkiem; 4 nowe eksporty |
| `wine/ps5/input/pw_dualsense.h` | raporty USB DualSense (wejście 1, wyjście 2, raporty funkcji: kalibracja, parowanie, firmware), deskryptor HID, przeliczenie efektów spustów na tryby libScePad |
| Wine 0474 (`wow64win`) | konwersja `INPUT` w `NtUserSendHardwareInput` dla procesów 32-bitowych (bez niej raw input 32-bitowej gry przychodził jako komunikat 0) |
| Wine 0475 (`xinput1_3`) | urządzenie HID `\Device\PwDualSense` w procesie gry (menedżer urządzeń w serwerze, volatile klucze `Enum\HID\VID_054C&PID_0CE6&MI_03` i interfejs HID, wątek obsługujący I/O jak hidclass.sys: kolejki raportów, 250 raportów/s, ioctl HID, raw input; dane preparsed z kodu hidparse.sys); XInput w tym trybie nie widzi pada Xboxa |
| Wine 0476 (`ntdll` PE) | przy `PW_DUALSENSE=1` ładuje `system32\xinput1_3.dll` zaraz po zależnościach modułu głównego (w WoW64 strona 32-bitowa) |
| `tools/build_wine_ps5.sh` | `wow64win` wśród modułów PE (x86_64), `pw_dualsense.h` obok `xinput1_3/unixlib.c`, nowe eksporty `ntdll.prx` |

**Nasza 0005 (pasek świetlny, spusty).** Bez `PW_PC5` (nasz tytuł nie zawiera ekranów PC5) 0004
stosuje tylko silniki. 0005 wysyła resztę przez libScePad: `scePadSetLightBar` i
`scePadSetTriggerEffect` (120-bajtowy `ScePadTriggerEffectParam`, układ jak w PC5
`title/pc5_game_ps5.c`, `_Static_assert`), każde dopiero gdy gra je ustawi i potem tylko przy zmianie
(`pw_wine_dualsense_feedback` — gry powtarzają raport co klatkę); przy zamykaniu gry (kombinacja
lub termin) spusty bez efektu i `scePadResetLightBar`, jak zatrzymanie silników. Logi:
`PW_WINE64 dualsense light=… / triggers=… / reset …` (pierwsza zmiana i każdy błąd). Nowe importy
tytułu: `scePadSetMotionSensorState` (0004), `scePadSetLightBar`, `scePadResetLightBar`,
`scePadSetTriggerEffect` (0005) — wszystkie w `libScePad.so` SDK v0.42.

**Budowa.** `build-wine-ps5.sh` w wariancie `patched` stosuje `upstream-patches/` (#688), potem
całą serię forka (`patches/`, montowane `/patches`) — drzewo modułów = drzewo z `ps5steam-source/`.
`build_wine_ps5.sh` uruchamiany jest w postaci, w jakiej zostawia go 0004 (dodaje `wow64win` i
staging nagłówka). `SOURCE_DATE_EPOCH` = czas commitu v0.2.0 (`1791634165`): linker MinGW wpisuje do
PE czas linkowania — jedyna różnica naszych modułów PE od wydania; ze stałą wartością moduły PE są
powtarzalne (PRX tego nie używają; kontrola PRX nadal bajt w bajt). Wyniki: `prx/`, `pe/<arch>-windows/`,
`compare.json` (PRX), `compare-pe.json` (PE: `identical`, `normalized_identical` — bez znacznika czasu
i sumy kontrolnej, `code_identical` — sekcje jak po załadowaniu, bez `.buildid` i debug).

**Kontrola (`wine-ps5 --control`, z tym samym `SOURCE_DATE_EPOCH`).** PRX jak w `.2` (9 modułów
bajt w bajt). Wszystkie moduły PE, które robi `build_wine_ps5.sh` v0.2.0 (`ntdll`, `win32u`,
`xinput1_1/1_2/1_3/1_4/uap`, `quartz`, `winevulkan`, `wow64`; i386 i x86_64) = wydanie poza znacznikiem
czasu i sumą kontrolną (5–6 bajtów nagłówka). `wow64win.dll` wydania pochodzi z Wine hosta upstream
(strip, wyrównanie 512): kontrola buduje go w tym samym drzewie — wszystkie sekcje pod tymi samymi
adresami z tą samą treścią, różni się tylko `.buildid` (hash debug info). Zatem środowisko odtwarza
upstream także dla PE.

**Wynik (powtarzalny — dwa przebiegi bajt w bajt).** Seria Wine 92 łatki (`5225538d…dcf10`).

| Moduł (`win/wine/lib/wine/…`) | Rozmiar | SHA-256 | Względem kontroli |
| --- | --- | --- | --- |
| `x86_64-unix/ntdll.prx` | 720 402 | `73cff6878d0ebfaf15aaa313cb2778c68296f212e9d11be96064c85bba392080` | +#688 +zlew DualSense |
| `x86_64-unix/xinput1_3.prx` | 8 278 | `47d0b227d9b6375efc2cfe4862f89c3fb04e58db3064b3a67793de723664819e` | raporty DualSense |
| `x86_64-windows/ntdll.dll` | 4 791 897 | `c5f1fe016b0cd8ac38bc907c17da06dbb37d86930149a2ed803b18574d74c0ad` | 0476 |
| `i386-windows/ntdll.dll` | 3 776 793 | `7d64fe4db5c31b12e9a30f745305fac982afbee0a91759ae6c2080f72648b69a` | 0476 |
| `x86_64-windows/xinput1_3.dll` | 594 204 | `a972c137bef7bcb1695ea930618fb675c6bfc36b3913e6aea5c4624908ec4ec1` | 0475 |
| `i386-windows/xinput1_3.dll` | 515 469 | `9386904d3fef7303d3d8263b94d113e7d631c4e748419c4300aca101774044c2` | 0475 |
| `x86_64-windows/wow64win.dll` | 2 065 214 | `d8bdb5a7cb1efb664ba8147cf931535090bd400a401c76057c10c50a67db4a3d` | 0474 (niestripowany, jak w PC5) |

`xinput1_1/1_2/1_4/uap` też zostały przebudowane (wspólne źródła z `xinput1_3`), ale różnią się
tylko informacją debug i `.buildid` (0475 przesuwa numery linii) — kod = wydanie, więc nie są
wysyłane. Pozostałe moduły PE kodowo = wydanie. `ntdll.shared.elf`: eksporty 766 → 771
(`__wine_ps5_memory_budget`, `pw_wine_dualsense`, `pw_wine_dualsense_output`,
`pw_wine_dualsense_report`, `pw_wine_set_dualsense`), importy 173 → 175 (te z #688), `NEEDED` bez
zmian; raport upstream: 0 nierozwiązanych, 0 `title_unbound`/`webkit_unbound`, 0 surowych `syscall`
(też dla `xinput1_3`); ostrzeżenia linkowania = kontrola. Testy w kontenerze: `test_pw_wine_dmem_ps5`,
`tests/test_build_wine_ps5.py` (92 łatki), `test_pw_dualsense`, `test_pw_wine_sink`,
`test_pw_wine_display`, `test_pw_pad_ps5` — zaliczone. Tytuł: `eboot.bin` 153 305 B
`8e0745ca0eeb4b24fc23141b444c01b65d9079aba0f16670050770c4b5458021`, `PW_BUILD_ID`
`ad9fb0244034ea6d4119651427f631a6f088086c` (dwa przebiegi bajt w bajt), testy forka + `test_pw_pad_ps5`,
`test_pw_dualsense` w Linuksie.

**Szablon — `template-retag` (D13).** 0474–0476 nie są pod `__PROSPERO__` (`host-effect.txt`:
`dlls/ntdll/loader.c`, `dlls/wow64win/user.c`, `dlls/xinput1_3/*` różnią się w Wine hosta), więc Wine
hosta z nową serią zapisałby do prefiksu inne bajty — ale tylko w zastępnikach PE (`system32`/`syswow64`
`ntdll.dll`, `xinput1_3.dll`, `wow64win.dll`, z sygnaturą „Wine builtin DLL”). Loader Wine 490f6d5
(`dlls/ntdll/unix/loader.c` `load_builtin`: `wine_builtin` → `LO_BUILTIN_NATIVE` → `find_builtin_dll`)
ładuje wtedy moduł z `win/wine/lib/wine` runtime, nie plik z prefiksu — tak jest już w `.1/.2`:
zastępniki `xinput1_3`/`ntdll` szablonu mają inny kod niż moduły wydania (szablon pisze Wine hosta bez
`__PROSPERO__`). `wineboot` nie wykonuje zmienionego kodu (`PW_DUALSENSE` nieustawione, xinput bez
rejestracji, brak sprzętowego wejścia z procesów 32-bitowych), więc rejestr i pozostałe pliki byłyby
takie same. Przebudowa dałaby inny zip (`wineboot` nie jest powtarzalny) bez znaczenia dla działania.
Szablon `0.2.0-ps5steam.3` = pliki `.1` + nowy `template.json`: zip
`0779e0531c95f81cdaf2b69a39754bb5b0644c31c4583323ae34892053217eae` (124 053 048 B, dwa przebiegi
bajt w bajt), `template.json` `2b91b3c4…13db`.

**Czego nie przenosimy (oceniono).**

- **PC5 0005 (Windows.Gaming.Input, łatka Wine 0477)** — dotyczy tylko trybu `xinput` („only xinput
  mode publishes the controller”), więc nic nie wnosi do `dualsense`; zmienia
  `windows.gaming.input.dll`, który wydanie bierze z Wine hosta (strip) i którego budowa PS5 nie robi —
  brak kontroli, która potwierdziłaby wysyłany moduł; kontekst 3 plików dokumentacji też się nie zgadza.
  Kandydat na osobne wydanie z celem „gry Unity w trybie xinput”.
- **PC5 0013 (klawisze okienek, łatka Wine 0911)** — wymaga przebudowanego `win32u.prx`, a nasza
  kontrola `win32u.prx` różni się od wydania kodem dwóch funkcji (1 198 B przy tym samym rozmiarze,
  przyczyna nieustalona): wysyłka zmieniłaby też win32u w sposób, którego żadna łatka nie wyjaśnia;
  zmienia przy okazji tryb `xinput` (Krzyżyk i krzyżak jako Enter/strzałki w okienkach). Najpierw
  wyjaśnić różnicę `win32u`.

**Profil (generator aplikacji).** Tryb wymaga w profilu tylko sekcji `[input]` z linią
`mode = dualsense` (dokładnie tak, małymi literami; parser z 0003). Aplikacja już ją emituje
(`runtime_profile_render` dla `RUNTIME_INPUT_DUALSENSE`, odmowa `RUNTIME_E_UNSUPPORTED` bez
`RUNTIME_CAP_DUALSENSE`; harness WP-F `render` z `caps` 47 → `[input]\nmode = dualsense`). Uwagi:
`mode` profilu wygrywa z `mode` presetu; powiązania przycisków (`cross = …`) i `mouse = …_stick`
nadal dodają klawisze/kursor obok DualSense — dla „czystego” DualSense bez `preset`, bez
powiązań i bez `mouse`; `PW_DUALSENSE` ustawia tytuł (nie podawać w `[debug] env`). XInput nie widzi
w tym trybie żadnego pada, więc gry tylko-XInput nie zobaczą kontrolera — domyślne `dualsense` tylko
dla gier, które obsługują DualSense/HID (SDL, Unity, porty Sony), reszta `xinput`.

## Runtime 0.2.0-ps5steam.4 (filmy, pad, dnsapi, D3D12, .NET)

Pełny opis, sumy, próby hosta, wdrożenie i wycofanie: [RUNTIME_04.md](RUNTIME_04.md). W skrócie:

- **Łatki forka 0006–0014** (`git am` po 0001–0005; 0009 nieużyty): 0006–0008 = PC5 v1.8.7 0009/0011/0037
  (strona uniksowa winegstreamer na FFmpeg 8.1.3, `winedmo.prx`, `winegstreamer.prx`, Wine 0490/0491), 0010 = upstream
  #695 (tryb wibracji DualSense), 0011–0013 = martwe strefy i siła wibracji (`[input] stick_deadzone`, `trigger_deadzone`,
  `rumble`, możliwość `deadzone`), 0014 = łatka Wine 0919 z PC5 0021 (dnsapi bez strony uniksowej). Seria Wine: 95 łatek,
  SHA-256 `a56c88b70776a7ec11e0b44820dc46b244586cc39b195330552508557e1582f3`.
- **FFmpeg**: `build-wine-ps5.sh` (wariant `patched`) pobiera FFmpeg z gita na commicie, który przypina
  `tools/build_ffmpeg_ps5.sh` z 0006, i sprawdza zgodność z `UPSTREAM.json wine_ps5.ffmpeg`; `build_wine_ps5.sh` dostaje
  `--ffmpeg-source`. Obraz `ps5steam-runtime-wineps5:2` ma `nasm` (asembler x86 FFmpeg). Kontrole po budowie:
  raport PRX `winedmo`/`winegstreamer` czysty (`prx-media.txt`: `unresolved`, `errors`, `title_unbound`, `webkit_unbound`,
  `raw_syscalls` puste), `config.h` FFmpeg bez GPL/nonfree/version3 (`ffmpeg-config.txt`), licencje → `licenses-ffmpeg/`.
- **PE `winegstreamer.dll`** (i386, x86_64): `build_wine_ps5.sh` go nie buduje (PC5 bierze go z Wine hosta), więc
  `build-wine-ps5.sh` konfiguruje osobne drzewo (`.deps/media-pe`) z `CONFIGURE_ARGS` skryptu + `--enable-winegstreamer`
  i strippuje wynik — bajt w bajt jak w budowie agenta wideo.
- **Moduły nowe dla wydania**: `wine_ps5.added` (winedmo/winegstreamer PRX, `winegstreamer.dll`); `build_package`
  odmawia modułu spoza wydania, którego tam nie ma. `dnsapi.dll` (i386, x86_64) zastępuje moduł wydania.
- **Komponenty** (`UPSTREAM.json components`, `runtime_build.py components`): Wine Mono 11.3.0 z przypiętego archiwum bez
  `lib/mono/*-api` i bez dowiązań (519 plików, suma drzewa), VKD3D-Proton 3.0.1 z łatką PC5 FL 12_0 (cztery DLL,
  z `scripts/runtime04_pe.py vkd3d-build`), `Microsoft.NET` z `winemono-support.msi` (60 plików). Rejestry
  `docker/runtime/prefix-media.reg` i `prefix-dotnet.reg` są w repozytorium (sumy w `components.*.files_in_repo`).
- **Szablon `.4`** = pliki szablonu `content_version` (.1, sprawdzone z jego `template.json`) + nakładka
  (VKD3D → `system32`/`syswow64`, `winegstreamer.dll` → `system32`/`syswow64`, `Microsoft.NET`) + oba rejestry scalone
  z `system.reg` (`make_template.apply_overlay`/`merge_registry`, ta sama reguła co `runtime_prefix_registry` aplikacji:
  te same klucze zastąpione, `HKLM\System` pominięte). Bez wineboot, więc **powtarzalny** (`build.template.zip_sha256`).
  Pełna budowa (`template`) robi to samo (`make_template.py prefix --overlay/--registry`, `TEMPLATE_REGISTRIES`).
  `template-retag` odmawia, gdy lock ma komponenty. `DisableGstByteStreamHandler` nie jest ustawiane (ścieżka PC5).
- **Pakiet `.4`** niesie dodatkowo Wine Mono (`win/wine/share/wine/mono/wine-mono-11.3.0/`), licencje FFmpeg,
  VKD3D-Proton i Wine Mono (`win/wine/share/wine/licenses/`), `prefix-media.reg` i `prefix-dotnet.reg` w katalogu tytułu
  (aplikacja scala je raz do starszych prefiksów, możliwości `media`/`dotnet`) oraz łatkę VKD3D w
  `ps5steam-source/vkd3d-proton/`; `SOURCE.txt` wymienia FFmpeg, VKD3D-Proton i Wine Mono.

## Runtime 0.2.0-ps5steam.5 (DualSense w grze, przełączanie sterowania)

Pełny opis, kontrakt z aplikacją, sumy, próby hosta, wdrożenie i wycofanie do `.4`: [RUNTIME_05.md](RUNTIME_05.md). W skrócie:

- **Łatki forka 0015–0020** (`git am` po 0001–0014): 0015 efekty triggerów 0x11/0x12 i Machine, 0016 podsumowanie sesji
  DualSense (tytuł + eksporty sinka `pw_wine_dualsense_reads`/`pw_wine_dualsense_read_count` + **łatka Wine 0920**
  w `wine/patches/`: xinput liczy raporty wejściowe pobrane przez grę), 0017 = upstream #725 `83708cd` (cherry-pick,
  autor zachowany), 0018 `[input] trigger_rumble`/`trigger_resistance` (pomysł #712 `26bf664`, reguły PC5), 0019
  `[input] light_bar`, 0020 `[input] switch`/`switch_preset` (Create + △). Możliwości: `ds_summary` (0016), `ds_extras`
  (0018, 0019), `input_switch` (0020); `docker/runtime/runtime_manifest.py` `CAPABILITIES` je zna.
- **Seria Wine: 96 łatek** (95 z `.4` + 0920). Zmienione moduły: `ntdll.prx` (dwa eksporty sinka), `xinput1_3.prx`,
  PE `xinput1_3.dll` (i386, x86_64); pozostałe wysyłane moduły bajt w bajt jak w `.4`.
- **Szablon `.5`** = `template-overlay` jak w `.4` (te same pliki pod nową wersją; zmienione moduły nie są w prefiksie,
  tylko w `win/wine/lib/wine` — D13).
- Kolejność: `verify` → `title` → `wine-ps5` → `template-overlay` → `package` (komponenty bez zmian, z `.4`);
  logi: `logs/runtime05/`. Testy hosta: `tests/test_runtime05_pad.py`, `tests/test_runtime_build.py`.

## Runtime 0.2.0-ps5steam.23 (łatki Zink, DXVK 3.1.1, ładowacz procesów pomocniczych)

Pełny opis, kontrakt z aplikacją, sumy i wycofanie do `.22`: [RUNTIME_23.md](RUNTIME_23.md). Nowe w budowie:

- **RADV `--jobs`:** `python3 scripts/runtime_build.py radv --jobs 3` (domyślnie 6, przekazywane jako `JOBS` do
  `build-radv-title.sh`); RADV 0013–0015 w `third_party/prospero-win/patches/radv/`, `libvulkan.prx` przelinkowywany przez `wine-ps5`.
  `build-wine-ps5.sh` odmawia `libvulkan.prx` bez napisów `RADV_PS5_SPLIT_TRANSFERS`/`RADV_PS5_HIDDEN_SWAPCHAIN`/`RADV_PS5_MOVIE_TAKEOVER`.
- **Zink z łatkami:** `python3 scripts/runtime_build.py zink --jobs 3` nakłada `third_party/prospero-win/patches/zink/` na Zinka
  `components.zink.commit` jako jeden commit o stałych nazwach i datach (`docker/zink/build-zink.sh`) — rewizja
  `components.zink.patched_revision` (sprawdzana przed budową), katalog roboczy `/w/zink-<rewizja12>` w woluminie `ps5steam-zink`.
  Pliki krzyżowe dostają `-Wl,--no-insert-timestamp`, więc DLL są powtarzalne bit w bit (wcześniej różniły się znacznikiem czasu
  PE). Łatka trafia do pakietu jako `ps5steam-source/zink/0001-…` z wierszem w `SOURCE.txt`.
- **DXVK 3.1.1 (`components.dxvk3`):** `python3 scripts/runtime04_pe.py dxvk3-build --source .local/runtime04/pe/build/dxvk3-src --jobs 3`
  (źródło: klon doitsujin/dxvk v3.1.1 z podmodułami; łatki skopiowane do `.local/runtime04/pe/patches/dxvk3`; ten sam obraz co
  `dxvk-build`, `git am --keep-non-patch`), dwie rundy w `/build/dxvk` muszą być identyczne; potem `runtime_build.py components`.
  Pakiet kładzie DLL **obok tytułu** (`to: dxvk3` → `homebrew/PPSA99995/dxvk3/{x64,x86}`), nie do szablonu; możliwość `dxvk3`
  deklaruje `components.dxvk3.capabilities`.
- **Ładowacz dzieci `pw_child.elf` (C39):** `build-title.sh` buduje go obok `eboot.bin` (+ `pw_child.elf.sha256`). Zamek:
  `fork.child_loader_sha256` — `runtime_release.py pin` wypełnia go z `title-build/title/pw_child.elf`, gdy fork deklaruje
  `child_processes` (odmawia przy braku pliku albo innym skrócie niż przypięty), `bump` przenosi go do `fork.previous[<stara>]` i zeruje.
  `runtime_build.py package` wysyła `pw_child.elf` **tylko** przy możliwości `child_processes` i odmawia pliku innego niż przypięty
  (jak `eboot.bin`).
- **Rejestr WGI:** `docker/runtime/prefix-wgi.reg` (`components.wgi_registry`) scalany do `system.reg` szablonu
  (`build.template.registries`) i wysyłany jako `<runtime>/prefix-wgi.reg`; `prefix-media.reg` ma 68 sekcji.
- Kolejność `.23`: `bump` → fork 0074–0089 → `title` ×2 → `radv` ×2 → `zink` ×2 → `dxvk3-build` ×2 → `wine-ps5` ×2 → `components`
  → `verify` → `template-overlay` ×2 → `pin` → `package` ×2 → `pin` → `upload-dir --since 0.2.0-ps5steam.22`. Testy hosta:
  `tests/test_runtime23.py`, `tests/test_runtime_build.py` (`Components23`).

## Wydanie runtime: bump i pin

Wydanie `0.2.0-ps5pcgl.N+1` w locku robią dwa polecenia (`scripts/runtime_release.py`, testy `tests/test_runtime_bump.py`);
wcześniej robione ręcznie (tak powstało `.22` — [RUNTIME_22.md](RUNTIME_22.md)).

**Nazwy (od `.37`, [REBRAND.md](REBRAND.md)):** wersje `<upstream>-ps5pcgl.N` i dawne `<upstream>-ps5steam.N` to jedna numeracja
(`runtime_manifest.version_key`: `.37` ps5pcgl po `.36` ps5steam); `bump` daje zawsze rodzinę `ps5pcgl` (`--version` ze
starą rodziną odrzucane), a `problems` odrzuca wersję `ps5steam` po `ps5pcgl`. Z wersji wynikają nazwy:
`rm.manifest_name` (`ps5pcgl-runtime.json` / `ps5steam-runtime.json`), `rm.template_zip_name` i `rm.zip_root` szablonu z
budowy, katalogi na konsoli. Nigdy nie wydane wydanie zmienia nazwę przez `unpin --version 0.2.0-ps5pcgl.N` (ten sam numer,
nowa rodzina: wersja, `derivation_`/`files_`, `wine_ps5.checks.runtime_`; `previous` bez zmian; tylko `0.2.0-ps5steam.N` z
N ≥ 37, odmowa przy śladach wysyłki: `eboot.bin`/`pw.bin` lub pliki `pw-<wersja>/` w rekordzie dowolnej konsoli w `deploy-state`, tag wydania w `origin`; gdy `git ls-remote` nie odpowie — odmowa, chyba że `--offline-ok`), potem `template-overlay`,
`pin`, `package --in-title`, `publish` — tak `0.2.0-ps5steam.37` stało się `0.2.0-ps5pcgl.37` ([RUNTIME_37.md](RUNTIME_37.md)
§11).

1. Łatki forka w `third_party/prospero-win/patches/` (kolejne numery po ostatniej z locka).
2. `runtime_build.py bump` (`--dry-run` pokazuje różnicę locka i nic nie zapisuje):
   - `fork.runtime_version` → nowa wersja (`--version`, domyślnie następny numer), stara dopisana do
     `previous_runtime_versions`; `fork.previous[stara]` = `{eboot_sha256, eboot_build_id}`;
     `build.template.previous_zip_sha256[stara]` = dotychczasowy `zip_sha256`;
   - przypięcia nowego wydania (`fork.eboot_sha256`, `fork.eboot_build_id`, `build.template.zip_sha256`) zostają puste (`""`)
     do `pin` — `title`, `template-overlay` i `package` nie porównują wtedy sum;
   - nowe łatki trafiają na koniec `fork.patches` z sumą, pochodzeniem i możliwościami: pochodzenie z `Subject:` łatki
     autorstwa sysophelpera (`PS5 PC Game Launcher (sysophelper), LGPL-2.1-or-later: …`), łatka innego autora wymaga
     `--origin` (`tekst` przy jednej nowej łatce, `NNNN=tekst` przy kilku); możliwości `--capability cap` / `NNNN:cap`
     (nowe dopisywane do `fork.capabilities`). Przed zapisem pochodzenia `bump` scala wiersze `Subject:` i dekoduje RFC 2047.
3. Budowy jak zwykle: `title`, `wine-ps5` (gdy zmienia się Wine — moduły i `previous_modules_sha256` nadal ręcznie),
   `template-overlay` (albo `template-retag`), `package`.
4. `runtime_build.py pin --derivation '…' --changed '…'` zapisuje: sumę i build id `eboot.bin` z `title-build/title/`
   (`build_id.txt`; `patches.txt` musi mieć tyle łatek, ile lock), sumę zipu szablonu oraz `derivation_<v>` i `files_<v>`
   (liczba plików z jego `template.json`), wpis `wine_ps5.checks.runtime_<v>` (`date` — `--date`, domyślnie dziś,
   `changed_vs_<poprzednia>`, `wine_series`) i — gdy pakiet już jest — kopię locka
   `.toolchain/runtime/package/<v>/UPSTREAM-<v>.json` (dla wycofania `runtime_deploy.py --lock`). Bez pakietu: `package`,
   potem `pin` jeszcze raz (powtórzenie z tymi samymi budowami niczego nie zmienia).

**Przebudowa niewgranego wydania (`unpin`, od 2026-11-17):** gdy do przypiętego, ale nigdy niewgranego wydania dochodzą łatki
(dołożenie forka 0090–0093 do `.23`), `runtime_build.py unpin` zeruje (`""`) jego `fork.eboot_sha256`, `fork.eboot_build_id`,
`fork.child_loader_sha256` i `build.template.zip_sha256`, a resztę locka (łatki, poprzednie wydania, `derivation_<v>`, `wine_ps5`)
zostawia. Odmawia, gdy lock nie jest przypiętym wydaniem albo gdy przypięty `eboot.bin` jest w `.toolchain/runtime/deploy-state.json`
(wgrany na konsolę — takie wydanie się nie zmienia, tylko `bump`). Dalej jak po `bump`: `title`, `wine-ps5`, `template-overlay`, `pin`,
`package`, `pin`. Testy: `tests/test_runtime_bump.py` klasa `Unpin`.

Lock jest zapisywany w swoim formacie (wcięcie 2, kolejność kluczy, znak nowej linii na końcu, `ensure_ascii` jak w pliku —
odczyt i zapis bez zmian daje ten sam plik bajt w bajt). Odmowa, bez zapisu: lock w innym formacie, wersje nie po kolei, bieżąca
wersja wśród poprzednich, suma łatki inna niż w locku, nowa łatka przed ostatnią z locka, możliwość spoza
`runtime_manifest.CAPABILITIES`, drugi `bump` przed `pin`, `pin` innej budowy niż już przypięta, `eboot.bin` poprzedniego
wydania, szablon innej wersji albo z plikami spoza jego `template.json`, pakiet innego tytułu.

Testy wydań biorą „bieżącą wersję” z locka: `tests/test_runtime_build.py` (`test_version_pin`, pakiet, numery łatek),
`tests/test_runtime21.py`, `tests/test_runtime22.py` sprawdzają historyczne przypięcia swojego wydania jako bieżące albo jako
`previous`, więc wydanie samego tytułu nie psuje starszych testów.

## Pakiet runtime

`package/<wersja>/ps5steam-runtime-<wersja>.zip` — powtarzalny zip (sortowane wpisy, data
1980-01-01, tryby Uniksa) z **korzeniem w `/data`**:

```text
homebrew/PPSA99995/…                    wydanie v0.2.0; eboot.bin forka (0755); od .2 ntdll.prx z #688 (0755);
                                        od .3 też xinput1_3.prx (0755) i PE ntdll/xinput1_3/wow64win (0644)
homebrew/PPSA99995/ps5steam-runtime.json  manifest (src/runtime_prospero.h RUNTIME_MANIFEST_NAME)
homebrew/PPSA99995/ps5steam-source/     łatki forka + SOURCE.txt (źródło zmian LGPL obok binariów);
                                        upstream/ — commity upstream wbudowane w moduły Wine
ps5steam/runtime/gbe/release-2026_09_27/steam_api.dll, steam_api64.dll, LICENSE, SOURCE.txt, gbe.json
```

Obok: `package.json` (wersja, suma zipa, możliwości, suma `eboot.bin`, liczba plików),
`ps5steam-runtime.json`, `SHA256SUMS`. Szablon jest osobnym zipem (inny cykl życia: zmienia
się tylko z Wine). Instalacja na konsoli (próba 49/50): rozpakowanie do `/data`, prawa
wykonywania z manifestu (`runtime_check(..., RUNTIME_CHECK_REPAIR_EXEC)` naprawia je po FTP).

Stan: `0.2.0-ps5steam.4` — 2 333 pliki, 601 603 728 B, zip
`88ac7fac1b0120dee60f0bc112d168806b103940a6c619378f8b53efea6943b7` (235 149 401 B), manifest
`65dc4516f05305cac257948383dff5a8dd815051b44366a7b4b2d48c23db3ce8`, możliwości `return, exit, stick_keys, dualsense,
library128, vkd3d, deadzone, media, dotnet`; 13 modułów Wine (4 nowe), 528 plików komponentów; szablon `.4`
1 918 plików, zip `c68a6b505d733017bbe8fd7abcd7fd5ec0d7531851b74618e97fd6ce996b9991` ([RUNTIME_04.md](RUNTIME_04.md)).
Wdrożony na konsoli: `0.2.0-ps5steam.3` — 1 793 pliki, 436 077 588 B, zip
`3b307dea6bd019da5e503a4ab8713c99e90bb46bdcc0d65b6a33d2c63c9eece5` (154 903 645 B, dwa przebiegi bajt w
bajt), manifest `938048fd20a3053e40415bffd65bcf85d0397c4c7f0dafb3f1955fea444fe7b1`, możliwości
`return, exit, stick_keys, dualsense, library128`; `package.json` ma `wine_modules` (ścieżka → suma,
7 modułów) i `wine_patches`. Poprzednio `0.2.0-ps5steam.2` — 1 791 plików, 433 494 308 B, zip
`a38113a2c1fc4476ca43c76a5d79753359cc83f84a691eb0deff8b81feb070c0`, manifest `cce686ce…702790`;
`0.2.0-ps5steam.1` — 1 790 plików, 433 474 421 B, zip `d8f3b696…6ed440`
(sumy w weryfikacji).

## Wydanie GitHuba runtime'u (`publish`)

`python3 scripts/runtime_build.py publish [--version V] [--package DIR] [--out DIR] [--pin PLIK|--no-pin]` (2026-12-13)
robi z pakietu in-title (`package --in-title`, domyślnie `.toolchain/runtime/package/<wersja>-in-title`) folder wydania
`dist/release/runtime-<wersja>/`, z którego aplikacja pobiera runtime ([RUNTIME_FETCH.md](RUNTIME_FETCH.md)):

- `ps5pcgl-runtime-<wersja>.zip` — powtarzalny zip (sortowane wpisy, stałe daty) z `pw-<wersja>/` i `runtime/gbe/<tag>/`
  **bez `pw.bin`**; manifest w środku traci wpis `pw.bin`;
- `ps5pcgl-runtime.json` (ten manifest; do `.36` `ps5steam-runtime.json`), `SHA256SUMS`, `SOURCES.txt` (LGPL: seria łatek forka i przypięte rewizje
  upstreamu), `release.json` (sumy, liczby, rozmiar po rozpakowaniu) oraz `pw.bin` dla zipa aplikacji
  (`native_app.py release`);
- przypięcie aplikacji `src/runtime_pin_data.h` (zapisywane na końcu, tylko gdy się zmienia).

Folder powstaje w katalogu tymczasowym i jest sprawdzany przed przeniesieniem na miejsce: bezpieczne nazwy (`[A-Za-z0-9._-]`),
same zwykłe pliki, każdy plik manifestu i `gbe.json` obecny i zgodny, nic spoza manifestów, CRC zipa, `pw.bin` = wpis
manifestu pakietu. Na GitHub idzie 5 zasobów (zip, manifest, `release.json`, `SHA256SUMS`, `SOURCES.txt`) pod tagiem
`runtime-<wersja>`. Testy: `tests/test_runtime_fetch.py` (`test_publish_*`). `.36`: zip 374 019 138 B, sha256
`d1939ef846086269206494a8bf5397340b79af2856f48db2d9ba0dd681977d37`, 2 487 wpisów.

## Format manifestów (`docker/runtime/runtime_manifest.py`)

```json
{"format": "ps5steam-runtime/1", "version": "0.2.0-ps5steam.3",
 "capabilities": ["return", "exit", "stick_keys", "dualsense", "library128"],
 "kind": "prospero-win", "title_id": "PPSA99995", "base": "v0.2.0", "eboot": "fork",
 "patches": [{"file": "…", "sha256": "…"}],
 "wine": "rebuilt", "wine_patches": [{"file": "…", "sha256": "…", "commit": "083d450…"}],
 "wine_modules": [{"path": "win/wine/lib/wine/x86_64-unix/ntdll.prx", "sha256": "73cff687…"}, …],
 "template": "0.2.0-ps5steam.3", "gbe": "release-2026_09_27",
 "files": [{"exec": true, "path": "eboot.bin", "sha256": "…", "size": 147337}, …]}
```

Reguły = parser konsoli (`runtime_manifest_parse`/`safe_relative`, WP-F): wersja 1–31 znaków
`[A-Za-z0-9._+-]`; ścieżka 1–512 bajtów drukowalnego ASCII (0x20–0x7e) bez znaków zakazanych
w nazwach Windows (`\ : * ? " < > |`) — więc `Program Files (x86)` przechodzi — względna, bez
pustych/`.`/`..` części i spacji na brzegach części; `sha256` 64 małe hex; `exec` bool; `size` liczba ≥ 0;
≤ 65 536 plików, ≤ 8 MiB JSON. Jeden odrzucony wpis = konsola odrzuca cały manifest,
dlatego `make_template.py export` przerywa eksport przy każdym problemie (lista w
`path-report.json`, bez zipa). Zgodność reguł z kodem konsoli sprawdza test różnicowy
`ConsoleParserContract.test_path_rules_match_the_console`. Dodatkowo u nas: brak duplikatów bez względu na wielkość liter
(exFAT/Windows). Nadmiarowe klucze konsola pomija. Ten sam format mają `template.json`
(`kind: wine-prefix-template`, `dirs`, `wine_commit`, `windows_user`) i `gbe.json`. Plik
jest stabilny: nagłówek, potem jeden plik na linię.

## gbe_fork

Wysyłamy tylko `release/regular/x86/steam_api.dll` (9 192 360 B, `cae4372b…46a79c`) i
`release/regular/x64/steam_api64.dll` (11 431 336 B, `70d9826a…5445ea9`) — niezmienione, sumy
zgodne z przypięciami Playden. `src/steamworks_layer.c` (WP-G) dostaje katalog
`/data/ps5steam/runtime/gbe/release-2026_09_27/` jako `emulator_dir`. Sumy `steamclient_experimental`
są w locku tylko jako odniesienie dla eksperymentu 52a; `steamclient_extra_x86/x64.dll`
(łatanie SteamStub w pamięci niezależnie od licencji) — **nigdy** nie wysyłamy. Obserwacja:
znacznik DOS stub `VLV\0` pod 0x40 mają tylko DLL x64 (`steam_api64`, `steamclient64`), x86 nie.

## Postęp

| Czas (UTC) | Krok |
| --- | --- |
| 2026-10-24 22:01 | pobrania przypięte (sumy zgodne z raportem badawczym) |
| 22:07 | pierwsza próba Wine hosta: `configure` odmówił bez nagłówków X (stała linia upstream) → dodane `libx11-dev`, `libxext-dev` |
| 22:24 | start Wine hosta (`-j8`, emulacja amd64 na M-serii, ~840 linii logu `make`/min) |
| 22:27–22:38 | tytuł forka, kontrola v0.2.0, helper Lapy, DLL gbe, pakiet runtime — gotowe |
| 23:38 | budowa w emulacji przerwana po 74 min (~3 600 z ~8 000 obiektów) — za wolno; przejście na kompilację krzyżową (D8) |
| 23:54 | start Wine krzyżowego (`-j10`, natywnie arm64) |
| 2026-10-25 01:01–01:05 | `make` gotowe (67 min), instalacja i `strip` (465 MB) |
| 01:06 | pierwsze `wineboot` pod Rosettą: krok 32-bitowy pada (`syswow64` pusty, `check_wow64` zatrzymuje budowę); test `lretq` do 0x23 — brak trybu 32-bit w Rosetcie i qemu-user |
| 01:20–01:26 | DBT `wowprospero` + `wine.inf`; `ntdll.so` hosta bez selektora `%fs` 32-bit (`int $0x80` zabija proces WoW64 pod Rosettą — diagnoza `strace` + wydruki etapów) |
| 01:27 | test: `wineboot` 45 s, `syswow64` 850 plików, 32-bitowy `cmd.exe /c echo` przez DBT → `hello32` |
| 01:28–01:30 | `runtime_build.py template` — szablon gotowy; kopia kodem WP-F (`runtime_prefix_prepare`) rc 0, 1 856 plików, `managed_end` 0 |
| 15:05–15:13 | **0.2.0-ps5steam.2** (#688): rozpoznanie upstream (`083d450` stosuje się na v0.2.0, nie zależy od reszty), `Dockerfile.wineps5`, `build-wine-ps5.sh`, przypięcia w `UPSTREAM.json`, FreeType 2.13.3 pobrany (suma zgodna) |
| 15:14–15:16 | pierwszy przebieg: narzędzia Wine natywnie OK; zlib foundation wymaga `wget` → dodany do obrazu |
| 15:17 | `template-retag` → `ps5steam-template-0.2.0-ps5steam.2.zip` `3c71fccd…` (powtórzony: ta sama suma) |
| 15:18–15:21 | `wine-ps5` (patched, `-j8`): `build_wine_ps5.sh` 3 min, `ntdll.prx` `9c6d95bf…`, kontrole i testy upstream zaliczone |
| 15:22–15:25 | `wine-ps5 --control`: `ntdll.prx` = wydanie bajt w bajt (`abf33f75…`) + 7 innych modułów identycznych (pierwszy start przerwany ręcznie — edycja skryptu w trakcie; od tej pory kontener uruchamia kopię) |
| 15:25–15:31 | `wine-ps5` ponownie (kontrola `host-effect` bez białych znaków): ten sam `ntdll.prx`; `package` → `a38113a2…`; `upload-dir` (rename i full); sprawdzenie kodem konsoli i porównanie drzew |
| 17:00–17:20 | **0.2.0-ps5steam.3**: przegląd PC5 0004/0005/0013, przeniesienie 0004 na naszą serię (4 konteksty), własna 0005, przegląd 0475 (bez sieci/plików) |
| 17:21–17:22 | `title` → `8e0745ca…` (testy forka + `test_pw_pad_ps5`, `test_pw_dualsense`) |
| 17:21–17:33 | `wine-ps5` (4 podejścia: sprawdzanie `host-effect` dla plików tworzonych przez łatkę — `git apply` na pusty plik i `grep -v` bez wyniku przy `pipefail`; poprawione), kontrola, drugi przebieg — moduły powtarzalne |
| 17:35–17:45 | `template-retag` (×2) `0779e053…`, `package` (×2) `3b307dea…`, `upload-dir --since .2` (13 plików + zmiana nazwy), symulacja konsoli harnessem WP-F |

Bieżący stan: `python3 scripts/runtime_build.py status` (pole `wine_ps5` — ostatnie etapy i stan
kontenerów `wine-ps5`, `artifacts.wine_ps5_ntdll` — suma zbudowanego `ntdll.prx`; pole `runner` — proces w tle z
`--detach`, `cross_container`/`container` — stan kontenerów, `wine_modules` — zlinkowane moduły PE;
linkowanie idzie pod koniec `make`, więc ten licznik długo stoi). Wznowienie po przerwie (restart
Dockera, zamknięcie Maca): `python3 scripts/runtime_build.py template --detach` — kontenery
startują od nowa, drzewa w woluminie zostają; gotowe Wine jest oznaczone plikiem
`/work/wine-cross/.ps5steam-done` (wariant `upstream`: `/work/wine-host/.ps5steam-done`), DBT —
`/work/wine-cross/install/.ps5steam-dbt` (stempel wejść), i nie są budowane ponownie.
Wolumin zawiera też niedokończone drzewo `wine-host` z próby w emulacji — można je usunąć
(`docker run --rm -v ps5steam-runtime-work:/work ubuntu rm -rf /work/wine-host`).

## Decyzje

- **D1** Budujemy tylko tytuł forka i podmieniamy `eboot.bin` w wydaniu v0.2.0 — pełna budowa
  Wine dla PS5 nie jest potrzebna dla łatek tytułu (DESIGN WP-K).
- **D2** Tytuł i Lapy w kontenerze natywnym (arm64), nie amd64: kod PS5 nie zależy od maszyny
  budującej, a emulacja jest ~9× wolniejsza (pomiar pętli powłoki: 12,1 s vs 1,3 s).
- **D3** DXVK 2.6.2-prospero2 (pin v0.2.0), w szablonie bez nadpisania w rejestrze.
- **D4** Szablon bez stempla; puste katalogi z `.ps5steam-keep`; wersja = wersja runtime.
- **D5** Pakiet z korzeniem `/data`; gbe w `/data/ps5steam/runtime/gbe/<tag>/` (nie w katalogu
  tytułu, który podmieniamy w całości przy aktualizacji).
- **D6** Fork bez HUD/`menu` (powody wyżej); możliwości w manifeście tylko dla tego, co tytuł
  naprawdę robi (`dualsense` od `.3`, gdy 0004 + 0005 i moduły Wine są w pakiecie).
- **D7** Ścieżki z `(`, `)` (np. `drive_c/Program Files (x86)`) zostają w `template.json` —
  szablon ma być wierny. Parser WP-F je przyjmuje; `runtime_manifest.py` stosuje od weryfikacji
  dokładnie te same reguły (wcześniej był ostrzejszy i tylko raportował nawiasy), a eksport
  szablonu z jakąkolwiek ścieżką odrzucaną przez konsolę kończy się błędem. `path-report.json`
  wymienia odrzucenia (dla gotowego szablonu: brak) i znaki spoza `[A-Za-z0-9/._+ -]` (`(`, `)`).
- **D8** Wine hosta do szablonu kompilowane krzyżowo na arm64 (około godziny zamiast wielu godzin
  emulacji); wariant `upstream` zostaje jako odniesienie i zapas (host x86-64).
- **D9** 32-bitowy krok `wineboot` przez DBT prospero-win (Rosetta bez trybu 32-bitowego);
  `wine.inf` hosta wskazuje `wowprospero.dll` — tę samą wartość co prefiks konsoli.
- **D10** Poprawka pamięci (#688) jako **v0.2.0 + jeden commit upstream**, nie przejście na nowszy
  upstream: reszta zmian po v0.2.0 (menu, DXVK prospero3, łatki 0145/0965/0970–0973) zmienia
  zachowanie i wymagałaby nowych prób; tytuł forka zostaje bez zmian (`eboot.bin` `49ae1f91…`).
- **D11** Moduły Wine budowane natywnie (arm64) niezmienionym `build_wine_ps5.sh`, w ścieżce
  budowy wydania — dzięki temu budowa kontrolna odtwarza `ntdll.prx` v0.2.0 bajt w bajt.
  Wysyłamy tylko moduły z `wine_ps5.ship` (od `.3`: `ntdll.prx`, `xinput1_3.prx`, PE `ntdll`,
  `xinput1_3`, `wow64win`); reszta zostaje z wydania (część różni się w naszej budowie: brak
  GnuTLS/RADV, `win32u`).
- **D12** Szablon nowej wersji runtime z tych samych plików (`template-retag`), gdy nowe łatki Wine
  nie zmieniają Wine hosta (`host-effect.txt`); `wineboot` nie jest powtarzalny, więc przebudowa
  dałaby inny zip bez zmiany treści. Wersja szablonu nadal = wersja runtime (wymóg konsoli).

- **D13** Szablon `.3` = pliki `.1` (`template-retag`), choć 0474–0476 zmieniają Wine hosta: różnice
  dotyczyłyby wyłącznie zastępników PE, które loader podmienia modułami runtime, a `wineboot` nie
  wykonuje zmienionego kodu (sekcja DualSense). Gdy przyszła łatka zmieni rejestr, `wine.inf` albo moduł
  bez odpowiednika w `win/wine/lib/wine` — przebudowa szablonu.
- **D14** Moduły PE wysyłamy tylko, gdy ich kod różni się od kontroli (`compare-pe.json`
  `code_identical`); przebudowane z innymi numerami linii, ale z tym samym kodem — zostają z wydania.
  Powtarzalność PE przez `SOURCE_DATE_EPOCH` (czas commitu v0.2.0), skrypt upstream bez zmian.
- **D16** (2026-10-26, krok 4 planu nocnego) Bez łatki tytułu i bez wersji `0.2.0-ps5steam.4` dla „Log diagnostyczny
  Wine”. Rozpoznanie w drzewie tytułu z woluminu `ps5steam-runtime-title-work` (`ad9fb02` = v0.2.0 + 0001–0005):
  `src/pw_game_profile.c` `debug_field` przyjmuje `[debug] winedebug = <kanały>` (`[A-Za-z0-9_+\-,=.]`, < 128 B, raz),
  `native/wine64_main.c` podstawia go za `PW_WINE64_DEBUG` (`err+all,+loaddll,+process`) w środowisku Wine i loguje
  `PW_WINE64 winedebug=…`; łatki 0001–0005 tych miejsc nie dotykają, a vendorowany parser
  (`third_party/prospero-win-parsers`) ma ten sam kod. Łatka dodająca drugi klucz (`wine_debug`) powielałaby istniejący,
  wymagałaby nowego `eboot.bin` (nowy build id), wysyłki (`upload-dir`: `eboot.bin` + manifest), szablonu `template-retag`
  i prób tytułu na PS5 — bez żadnego zysku funkcjonalnego.
  Zamiast tego możliwość `wine_debug` (nowa nazwa w `runtime_manifest.CAPABILITIES`) aplikacja **wywodzi z wersji**
  `0.2.0`/`0.2.0-*` (`runtime_version_capabilities`); manifest runtime innej wersji musi ją zadeklarować. Pakiet `.3`
  i `dist/` bez zmian (nie ma czego wysyłać: `dist/console-upload-runtime4/` nie powstał).
- **D17** (`.4`) Filmy drogą PC5 (strona uniksowa winegstreamer na FFmpeg, 0490/0491), nie Playden (GStreamer) ani
  winedmo z GE-Proton: ta sama baza (v0.2.0 + Wine `490f6d5`) i potwierdzenie na konsolach PC5. FFmpeg tylko LGPL.
- **D18** (`.4`) Rejestracje i pliki w prefiksie: szablon ma oba (test hosta: bez któregokolwiek `0xC00D36C4`), starsze
  prefiksy dostają DLL przez odświeżenie `drive_c/windows` przy zmianie wersji, a rejestr przez jednorazowe scalenie
  (`prefix-*.reg`, znacznik `.ps5steam-reg-<rodzaj>` z sumą). Szablon `.4` przez nakładkę na pliki `.1` zamiast nowego
  wineboot: zmienia tylko to, co dokładamy, i jest powtarzalny.
- **D19** (`.4`) Wine Mono w pakiecie bez `lib/mono/*-api` i bez dowiązań — dokładnie ten zestaw, który od 2026-10-27
  działa na konsoli (Brothers) i był testowany na hoście; `.NET` w rejestrze z `winemono-support.msi`, nie przez msi
  w każdym prefiksie.
- **D20** (`.4`) VKD3D-Proton w szablonie bez `DllOverrides`: `d3d12,d3d12core=n,b` dopisuje aplikacja tylko grom D3D12
  (możliwość `vkd3d`); pozostałe gry ładują wbudowane `d3d12` wydania z `win/wine/lib/wine`.
- **D15** Z PC5 bierzemy tylko 0004 (+ własna 0005 zamiast kodu ekranów PC5): 0005 PC5 (WGI) dotyczy
  trybu `xinput` i modułu bez kontroli, 0013 wymaga `win32u.prx` z niewyjaśnioną różnicą wobec wydania.

## Znane braki

- Szablon zrobiony Wine bez X11/FreeType po stronie uniksowej: rejestr czcionek i
  `winex11.drv` różnią się od budowy na PC; konsola ma własny sterownik ekranu, a win32u
  rejestruje czcionki przy starcie — do potwierdzenia w próbie 49/50 (gra z tekstem GDI).
- Wariant `upstream` (pełne `build_host_wine.sh` w emulacji) nie został dokończony — na Macu
  M-serii trwałby wiele godzin; zostaje jako odniesienie dla hosta x86-64.
- Nic nie było uruchomione na PS5 (13.60): tytuł forka, ścieżka powrotu, helper PPSA99587.
- `exit=unknown` zawsze (brak kodu wyjścia gry w tytule).
- Łatka gbe dla biletu własności (52a krok 1) — poza WP-K, nie zrobiona.
- `0.2.0-ps5steam.2` nie był jeszcze uruchomiony na PS5: do sprawdzenia linia
  `wine: memory … MiB` w logu sesji i start Euro Truck Simulator 2 (wcześniej 546 MiB / 0 MiB).
  Wartości to szacunek (wolny blok direct memory, minimum 1 GiB), bez rezerwacji — alokacja może
  zawieść poniżej podanej dostępności (zastrzeżenie upstream).
- `win32u.prx` z naszej budowy różni się od wydania o 1 198 B (nie wysyłamy, przyczyna nieustalona;
  różny kod dwóch funkcji); gdyby kiedyś trzeba było przebudować `win32u` (np. PC5 0013), najpierw
  wyjaśnić tę różnicę.
- `0.2.0-ps5steam.3` nie był uruchomiony na PS5. Ścieżka DualSense (urządzenie HID w procesie gry,
  raw input, DirectInput, SDL HIDAPI) testowana przez PC5 na Wine PC z atrapą tytułu, u nas tylko
  testami hosta (raporty, zlew, stan pada, parametr libScePad) — działania w grze nie widziano.
  Układ `ScePadTriggerEffectParam` (120 B) wzięty z PC5 (używany przez PC5 na konsoli), nie z dokumentacji SDK.
- `[debug] winedebug` (D16) nie był jeszcze użyty na PS5: do sprawdzenia linia `PW_WINE64 winedebug=err+all,+seh,…`
  w `/data/prospero-win/logs/session-N.log` i dodatkowe kanały (`+seh`, `+loaddll`) w logu gry; przy „Szczegółowy”
  także, czy rotacja logu (2 × 1 MB) i bufor 512 KiB nie gubią początku sesji.
- `0.2.0-ps5steam.4` nie był uruchomiony na PS5 (lista prób: [RUNTIME_04.md](RUNTIME_04.md)). Nieprzeniesione: DXVK 0003
  PC5 (film D3D9→D3D11), PC5 0021 Wine 0917/0918/0920. `dnsapi.dll` wysyłany niestripowany (409 KB / 344 KB), jak ntdll.
- `wow64win.dll` wysyłany niestripowany (2 MB zamiast 194 KB wydania) — tak robi PC5; kod sekcji
  ładowanych jak w kontroli poza zmianą 0474.
