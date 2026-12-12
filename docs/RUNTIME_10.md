# Runtime `0.2.0-ps5steam.10` — mapa deskryptorów tytułu i pamięć podręczna RADV w jednej części (Batman: Arkham Origins)

[English version](en/RUNTIME_10.md)

Stan: 2026-11-01, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.9` (aplikacja
`dc37bd4f8ef2`). Kontrakt aplikacja ↔ runtime **bez zmian**. Wycofanie do `.9` w §4. Poprzednie: [RUNTIME_09.md](RUNTIME_09.md).
Wydanie diagnostyczne z jedną poprawką, którą wskazuje kod (§2).

## 1. Diagnoza z `.9`

`logs/origins9/session-6/7.log`: spis serwera (0994) przy `EMFILE` — `files emfile open=38 pinned=38 live=0 parked=0 …`,
tytuł w tej samej chwili — `files emfile=1 open=281 dirs=6 fds=765 fifos=51 sockets=419 other=14`. Serwer trzyma więc 38
plików (wszystkie w pamięci podręcznej klienta, czyli razem ~76 deskryptorów), a ~200 zwykłych plików trzyma coś poza
wineserverem — parkowanie (0993/0994) tego nie obejmie. Przebieg `files` w liniach `alive`: 18 → 43 → 75, potem **+174
w ciągu 3 s** (t=14007,8 → 14010,8) — dokładnie po utworzeniu urządzenia Vulkan przez DXVK (`D3D11InternalCreateDevice`,
`Driver : radv 26.2.0`, t=14007,6) — i dalej 249–279. Gniazda i potoki rosną razem z wątkami gry (nie tracą się z czasem:
730 → 751 w ciągu minuty, liczba stała przy stałym `files`).

## 2. Przyczyna w kodzie: baza Mesy z wbudowanymi shaderami RADV

- RADV trzyma wbudowane (meta) shadery w osobnej pamięci podręcznej
  `disk_cache_create_custom("RADV", …, "radv_builtin_shaders", 32 MiB)` (`src/amd/vulkan/radv_physical_device.c`), a
  `disk_cache_create_custom` zawsze tworzy **bazę Mesy** (`DISK_CACHE_DATABASE`, `src/util/disk_cache.c`).
- Baza jest wieloczęściowa: `MESA_DISK_CACHE_DATABASE_NUM_PARTS`, domyślnie **50** (`src/util/mesa_cache_db_multipart.c`).
  Części otwierają się przy pierwszym użyciu, ale odczyt, który nie trafia, **przechodzi przez wszystkie części**
  (`mesa_cache_db_multipart_read_entry`) i otwiera każdą: `mesa_cache.db` i `mesa_cache.idx` (`mesa_db_fopen`) — **2 pliki
  na część, 100 plików**, otwartych do zniszczenia urządzenia. Tytuł PS5 może mieć ok. 250 plików z `open()`.
- RADV wydania (`libvulkan.prx` z v0.2.0) ma te teksty: `radv_builtin_shaders`, `MESA_DISK_CACHE_DATABASE_NUM_PARTS`,
  `%s/part%u`, `mesa_cache.db`, `mesa_cache.idx` (sprawdzone w `tests.test_runtime10`). Pamięć podręczną RADV
  przenieśliśmy do `<dane>/cache/radv` (`MESA_SHADER_CACHE_DIR`), więc jest włączona. Główna pamięć RADV to wieloplikowa
  pamięć Mesy (`MESA_DISK_CACHE_MULTI_FILE`, domyślnie), która nie trzyma plików otwartych.
- 174 nowe pliki w 3 s: 100 z tej bazy + reszta (pakiety gry, druga instancja Vulkan/DXGI?) — **mapa §3 to potwierdzi**.

**Poprawka (łatka 0032):** tytuł ustawia w środowisku Wine `MESA_DISK_CACHE_DATABASE_NUM_PARTS=1` (obok
`MESA_SHADER_CACHE_DIR`, zanim sterownik wystartuje) → baza ma jedną część, **2 pliki** zamiast 100. Linia profilu
`[debug] env = MESA_DISK_CACHE_DATABASE_NUM_PARTS=…` nadal ją nadpisuje. Istniejące części `part1`…`part49` na dysku
zostają nieużywane (najwyżej 32 MiB).

Pozostałe kandydatury z zadania (sprawdzone w kodzie):
- deskryptory klienta `uncached` — Wine (`server_get_unix_fd`) zamyka je po każdym wywołaniu (`needs_close`), a spis 0994
  pokazuje `uncached=0`; deskryptory przez `SCM_RIGHTS` (0110) trafiają do tablicy deskryptorów i są zamykane albo
  trzymane w pamięci podręcznej (pinned 38) — brak wycieku w kodzie;
- widoki obrazów i sekcji: 0870 zwalnia deskryptory obrazów (linie `released image-view fd`), spis 0994 — `image=0
  section=0`;
- DXVK 2.6: bez pamięci podręcznej stanu (usunięta w DXVK 2.0), logi na stderr;
- FAudio/FFmpeg: otwierają pliki tylko przez Wine (deskryptory serwera);
- moduły `.prx`/`.so`: ładowane przez loader systemu, deskryptor zamykany po zmapowaniu;
- gniazda/potoki: na wątek Wine (kanały żądań w trybie serwera w procesie), według Lobato nie liczą się do limitu plików.

## 3. Mapa deskryptorów (łatka 0031, diagnostyka)

Tytuł pyta jądro o swoje deskryptory (`sysctl kern.proc.filedesc`) i loguje (tylko liczby):
```
PW_WINE64 fdmap why=<start|alive|emfile|exit> total=… vreg=… vdir=… vother=… shm=… socket=… pipe=… fifo=… kqueue=… other=…
PW_WINE64 fdmap groups <klucz>=<n> …   (do 20 grup, po 5 w linii, potem others=<n>)
```
Klucz pliku: dwie ostatnie nazwy katalogów i rozszerzenie, ciągi cyfr zwinięte do `#` (np.
`SinglePlayer/CookedPCConsole/*.upk`, `radv_builtin_shaders/part#/*.db`), katalogi z `(dir)`, gniazda `(socket unix
stream)`, potoki `(pipe)`, pamięć dzielona `(shm)` — bez pełnych ścieżek. Kiedy: przy pierwszej linii `alive` i co 30
następnych (≤ 20 map), przy pierwszym „Too many open files” i przy końcu gry; gdy jądro nie odpowie —
`PW_WINE64 fdmap why=… unavailable errno=…`. Nowe importy tytułu: `sysctl`, `strrchr`.

## 4. Artefakty, sumy, wdrożenie, wycofanie

| Łatka forka | SHA-256 |
| --- | --- |
| `0031-ps5steam-a-map-of-the-title-s-descriptors-from-the-k.patch` (sysophelper) | `38f5db39c88810e44577a63cf2bca1da44f21d95279dd7ca1be10f1600b84cf9` |
| `0032-ps5steam-RADV-s-built-in-shader-cache-in-one-part-tw.patch` (sysophelper) | `68f36e0458625a67abdc24d94d861d25dead04ef17edf0995c93e382c926d43f` |

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` | `91e1eb746ae124853b5536a1d8d9afbf5b9bc8702dcb1a4350f567670cbcc033` | 173 993 B, build id `2e092778ce47f7b2f214d26862193f3775c3efe9` (`.9`: `7c2350ae…e07e`) |
| moduły Wine (37) | jak w `.9` | bajt w bajt (seria Wine 104 bez zmian) |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.10.zip` | `1489293b93fbc3ba758215accf71541ce66993c482703bceead0ccffd7bf6d08` | 243 338 756 B (628 867 833 B rozpakowane); manifest `9f83e7d133d7f7c1e6aa90201435010c67a9c4219d9852167a374493fa03eb49` |
| szablon `ps5steam-template-0.2.0-ps5steam.10.zip` | `244ffe30c0956da9c46fd2fe265a8b99a87594037433bd8946d296d0945557da` | 1 918 plików (treść jak `.9`) |
| lock `UPSTREAM-0.2.0-ps5steam.10.json` (w katalogu pakietu) | `acc1d72ba518a282ef50b87b6b20a1d08991ccb915bf1d661c2216716d96a8ab` | |

Powtarzalność: dwie budowy tytułu, `wine-ps5` z nową serią (37 modułów zgodnych z pinami), dwa `template-overlay`, dwa
`package` — sumy identyczne. Artefakty `.9` (pakiet `a3c7e670…a96b`) i starsze nietknięte; wejścia budowy `.9`:
`.toolchain/runtime/archive/0.2.0-ps5steam.9-build/`.

1. Za zgodą użytkownika, aplikacja zamknięta, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem
   `PS5_HOST=$PS5_HOST make deploy-runtime` (z głównego drzewa). Wysyłane: `eboot.bin`, manifest, źródła łatek; szablon
   `.10` — nowy katalog.
2. **Wycofanie do `.9`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.9/UPSTREAM-0.2.0-ps5steam.9.json` (najpierw `--dry-run`). Zapis w `PROGRESS.md`.
3. Do porównania bez wycofania: `[debug] env = MESA_DISK_CACHE_DATABASE_NUM_PARTS=50` w profilu Arkham przywraca stan `.9`.

## 5. Próby na hoście

- Na Macu: `test_pw_file_limits` (klucze grup: ścieżka gry, części bazy Mesy `part#`, katalog, brak rozszerzenia/ścieżki,
  długie rozszerzenie; grupy i ich kolejność, rodzaje, limit 64 grup), `test_pw_hid_ps5` — OK.
- Tytuł (Docker): testy forka OK; nowe importy `sysctl`, `strrchr`. Wine PS5: seria 104, moduły jak w `.9`.
- Testy projektu: `tests.test_runtime10` (lock, łatki, linie `fdmap`, zmienna Mesy, teksty RADV w `libvulkan.prx` wydania,
  dokumenty, artefakty), `tests.test_runtime09`, `tests.test_runtime_build`, `tests.test_runtime_deploy`,
  `tests.test_runtime_prospero` — wyniki w raporcie. `runtime_deploy.py --dry-run`: `.10` (2 366 + 1 919) i z lockiem `.9`.
- Nie da się na hoście: `kern.proc.filedesc` na PS5 (czy jądro odpowiada tytułowi) — próba F1.

## 6. Próby PS5 (jedno pytanie = jedna kontrola)

- F1. Czy log ma `PW_WINE64 fdmap why=start total=…` (a nie `unavailable`)?
- F2. Arkham Origins: czy nowa gra i wczytanie zapisu działają bez „Fatal error! ?INT?Version.ID…”?
- F3. Czy log **nie ma** `Too many open files`, a najwyższe `files=` w `alive` jest wyraźnie niższe niż 281 (np. ~180)?
- F4. Przepisać linie `PW_WINE64 fdmap groups …` z `why=alive` po wczytaniu (największe grupy) i z `why=exit`.
- F5. Jeśli gra nadal pada: przepisać `fdmap why=emfile` i `groups` z tej chwili.
- R1. A.D. 2044, GRIP — jak na `.9` (shadery RADV z jednej części bazy; pierwsze uruchomienie może kompilować więcej).

## 7. Pewność i ryzyka

- **Przyczyna 100 plików (baza `radv_builtin_shaders`): wysoka** z kodu Mesy i tekstów w RADV wydania; **czy to wystarcza
  dla Arkham: średnia** — z 174 nowych plików ok. 100 tłumaczy baza, reszty nie znam (mapa F4 pokaże).
- `NUM_PARTS=1`: cała baza 32 MiB w jednej części (`mesa_cache.db`); kompaktowanie przy przepełnieniu dotyczy jednej części;
  bez wpływu na główną pamięć shaderów RADV (wieloplikową).
- Mapa deskryptorów: `sysctl` na PS5 może być dla tytułu niedostępne (`unavailable errno=…`) — wtedy zostaje spis z `.8/.9`.
