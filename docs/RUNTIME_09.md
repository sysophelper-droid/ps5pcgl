# Runtime `0.2.0-ps5steam.9` — parkowanie plików zapisywalnych, z portem I/O i zmapowanych (Batman: Arkham Origins)

[English version](en/RUNTIME_09.md)

Stan: 2026-11-01, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.8` (aplikacja
`57a50949cc22`). Kontrakt aplikacja ↔ runtime **bez zmian**. Wycofanie do `.8` w §4. Poprzednie: [RUNTIME_08.md](RUNTIME_08.md).

## 1. Diagnoza

Na `.8` Arkham Origins pada tak samo („?INT?Version.ID…”, wczytanie zapisu zamyka grę). Log (`logs/origins8/session-4/5.log`):
`files nofile_soft=13952 … park_files=- cached_files=-`, przy błędzie `files emfile=1 open=281 dirs=6 fds=765 fifos=51
sockets=419 other=14`, w liniach `alive` `files` rośnie 243 → 279. Łatka Wine 0993 (Leonardo Lobato) jest włączona,
ale nie obejmuje plików, które trzyma gra.

**Kategoria — odtworzenie na hoście.** Wine hosta szablonu (ten sam `server/fd.c` tej serii, sprawdzone bajt w bajt) z
serwerem zbudowanym z 0871 + 0993 (`-DPS5_PARK_DIRECTORIES -DPS5_PARK_FILES`) i limitem 512 deskryptorów;
`scripts/filetest/wine_file_modes.c` trzyma 800 plików otwartych na jeden sposób i czyta każdy trzy razy:

| Tryb | Serwer bez parkowania | 0993 (`.8`) | 0993 + 0994 (`.9`) |
| --- | --- | --- | --- |
| `sync` (GENERIC_READ) | ~205–251 / 800 | **800** | **800** |
| `ovl` (FILE_FLAG_OVERLAPPED), `ovlnb` (+ NO_BUFFERING) | ~248 | **800** | **800** |
| `delete` (GENERIC_READ \| DELETE) | ~248 | **800** | **800** |
| `iocp` (overlapped + port I/O) | ~248 | ~248 ✗ | **800** |
| `rw` (GENERIC_READ \| GENERIC_WRITE), `rwwrite`, `ovlwrite` (zapisy, sprawdzone przez nowe uchwyty) | ~248 | ~248 ✗ | **800** |
| `wattr` (GENERIC_READ \| FILE_WRITE_ATTRIBUTES) | ~251 | ~248 ✗ | **800** |
| `map` (sekcja danych zostaje zmapowana, uchwyt pliku zamknięty) | ~247 | ~244 ✗ | **800** |

0993 nie parkuje: plików z **jakimkolwiek prawem zapisu** (`rw_mode != O_RDONLY`, w tym `FILE_WRITE_ATTRIBUTES`),
**związanych z portem I/O** (`fd->completion`) i **kopii deskryptora sekcji** (`dup_fd_object` — sekcja trzyma plik
otwarty, dopóki istnieje). Asynchroniczne (overlapped) odczyty plików Wine robi po stronie klienta (`pread`), więc same
nie blokują. Który z tych trzech trzyma UE3 w Arkham Origins — wykaże spis z §2 na konsoli; `.9` obejmuje wszystkie trzy.

U autora 0993 (`leolobato/prospero-win`) po `3926b27` (do `46a3203`, 2026-11-01) i upstream prospero-win nie ma
nowszych zmian parkowania ani zgłoszeń o UE3 z tym błędem — poprawka własna.

## 2. Zmiany w `.8` → `.9`

| Łatka forka | Autor | Co | SHA-256 |
| --- | --- | --- | --- |
| `0030-ps5steam-park-written-port-bound-and-mapped-files-Wi.patch` | sysophelper | łatka Wine **0994** (po 0993 w serii) | `fbad7330f82a6078aad0021c09af02c046bd540779a3c2d9a9af32541d17dc4b` |

Łatka Wine 0994 (`server/fd.c`, tylko pod `PS5_PARK_FILES`, czyli na PS5):
- **pliki z prawem zapisu**: śledzony jest każdy zwykły plik, otwierany ponownie ze swoim trybem (`O_RDWR`/`O_WRONLY`;
  nigdy `O_CREAT`/`O_EXCL`/`O_TRUNC`). Zapis to wywołanie klienta na jego kopii deskryptora, która dzieli otwarty plik —
  trafia do pliku niezależnie od deskryptora serwera; blokady, kolejki async i usuwanie trzymają plik żywym jak w 0993;
- **port I/O** (`fd->completion`) nie blokuje już parkowania — serwer wysyła zakończenia przez obiekt, nie deskryptor;
- **sekcje danych**: kopia deskryptora śledzonego pliku dla sekcji (`FILE_MAPPING_ACCESS`, bez `FILE_MAPPING_IMAGE`) jest
  parkowana jak plik i otwierana ponownie trybem pliku przy mapowaniu widoku/odczycie rozmiaru (`get_unix_fd`); obrazy
  zostają przy 0870;
- **spis** (pkt 1 zadania) na stderr serwera, w logu sesji jako `WINESERVER wine-ps5: files <emfile|open> open=… pinned=…
  live=… parked=… blocked=… image=… section=… deleting=… uncached=… other=… dirs=<otwarte>/<zaparkowane> ext <roz>=<n> …`
  (tylko liczby i rozszerzenia, do 6 + `others`): przy `EMFILE` (pierwsze 5 razy) i co 64 śledzone otwarcia (≤ 40 linii).
  `pinned` = pamięć podręczna klienta (pierwsze 48), `live` = do zaparkowania (w tym `blocked` — z blokadą/async/usuwaniem),
  `image`/`section` = kopie dla sekcji nieśledzone, `deleting`, `uncached`, `other` = reszta nieparkowana.
  Podsumowanie sesji z tytułu jak w `.8`: `PW_WINE64 files peak=… fds_peak=… emfile=…`.

Seria Wine: **104** łatki (103 z `.8` + 0994), SHA-256 `f8a89b3ac91a8881bceb9eab76906579ff28848b12f2c1896a69a186987cb0cd`.
Strojenie bez przebudowy jak w `.8`: `[debug] env = WINE_PS5_PARK_FILES=N`, `WINE_PS5_CACHED_FILES=N`.

## 3. Artefakty i sumy (2026-11-01)

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` | `7c2350ae2b256f221f7e6d97fd7846331dec3d7fbf1b04b27cb79c91bb37e07e` | 170 121 B, build id `ba3403eb84eba885b72e4a16a1e93e01b69724b6`; kod tytułu bez zmian (inny skrót serii łatek) |
| `x86_64-unix/wineserver.prx` | `469c87b93b06cd2047df673c643d0f7e0819387fedb2c738a52b5beb70cdc980` | 784 955 B (`.8`: `e2773c9c…fdd7`); raport PRX czysty |
| pozostałe moduły Wine (36) | jak w `.8` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.9.zip` | `a3c7e6709a28cb1cfd5957c32027c93602ed26d74038160aa0f028c7701ea96b` | 243 328 801 B (628 843 317 B rozpakowane); manifest `11d15a643908744bcdcf63fb9dfcd61d2f9977c754060d93b98788526f320c86` |
| szablon `ps5steam-template-0.2.0-ps5steam.9.zip` | `8fece8b19f1839a48f2b747f9e0f57bb92b39f7ada9cc02e6ebd8249fcead2b8` | 1 918 plików (treść jak `.8`) |
| lock `UPSTREAM-0.2.0-ps5steam.9.json` (w katalogu pakietu) | `a60d52f255cd558152e62c35a9ddd45c3de94947fbb2f39965ba7f604e0286f6` | |

Powtarzalność: dwie budowy tytułu, dwie `wine-ps5` (37 modułów), dwa `template-overlay`, dwa `package` — sumy identyczne.
Artefakty `.8` (pakiet `57c4bd96…f8b5`) i starsze nietknięte; wejścia budowy `.8`: `.toolchain/runtime/archive/0.2.0-ps5steam.8-build/`.

## 4. Wdrożenie i wycofanie

1. Za zgodą użytkownika, aplikacja zamknięta, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem
   `PS5_HOST=$PS5_HOST make deploy-runtime` (z głównego drzewa). Wysyłane: `eboot.bin`, `wineserver.prx`, manifest, źródła
   łatek; szablon `.9` — nowy katalog. Aplikacja bez zmian.
2. **Wycofanie do `.8`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.8/UPSTREAM-0.2.0-ps5steam.8.json` (najpierw `--dry-run`). Zapis w `PROGRESS.md`.

## 5. Próby na hoście

- **`scripts/filetest`** (tabela §1): `build.sh` (MinGW, obraz `ps5steam-ds5probe:1`), `build-server.sh` (serwer hosta
  z łatkami serii i flagami PS5), `run.sh` (Wine hosta, 512 deskryptorów, 800 plików, wszystkie tryby, spis serwera).
  0993: `iocp`, `rw`, `rwwrite`, `ovlwrite`, `wattr`, `map` — błąd przy ~250; 0994: wszystkie 10 trybów 800/800, zapisy
  odczytane z powrotem przez nowe uchwyty, spis pokazuje zaparkowane pliki. W `tests.test_runtime09` z `FILETEST_WINE=1`.
- Testy autorów 0993/0871 z tym samym serwerem (0993 i 0993 + 0994): `wine_file_handles` (1500 plików, zmiana nazwy,
  usuwanie, 300 czytelników) i `wine_directory_handles` (3001 katalogów) — pass.
- Tytuł (Docker) — testy forka OK; Wine PS5 — `wine ps5 patch series passed: 104 patch(es)`, testy dmem/DualSense/sink/display/pad OK.
- Testy projektu: `tests.test_runtime09`, `tests.test_runtime08`, `tests.test_runtime_build`, `tests.test_runtime_deploy`,
  `tests.test_runtime_prospero` — wyniki w raporcie. `runtime_deploy.py --dry-run`: `.9` (2 364 + 1 919) i z lockiem `.8` — `.8`.

## 6. Próby PS5 (jedno pytanie = jedna kontrola)

Batman: Arkham Origins
- B1. Czy nowa gra dochodzi do menu/rozgrywki bez „Fatal error! ?INT?Version.ID…”?
- B2. Czy wczytanie zapisu działa (gra się nie zamyka)?
- B3. Czy log sesji **nie ma** `Too many open files`, a ma linie `WINESERVER wine-ps5: files open …` (przepisać ostatnią:
  `pinned`, `live`, `parked`, `section`, `image`, `other`, `ext`)?
- B4. Jaki najwyższy `files=` w liniach `alive` i `files peak=…` po wyjściu?
- B5. Czy w grze (kilka minut) nie ma zacięć przy wczytywaniu?

Regresja
- R1. A.D. 2044 (film intro, gra) i GRIP (cały wyścig) jak na `.8`?
- R2. Czy zapisy gier (np. GRIP, A.D. 2044) zapisują się i wczytują po ponownym starcie (pliki z prawem zapisu są teraz parkowane)?
- R3. Czy klawiatura/mysz USB i blokada zrzutów jak na `.8`?

## 7. Pewność i ryzyka

- **Arkham Origins: średnia.** Z trzech kategorii, których 0993 nie parkuje, każda daje na hoście dokładnie obraz z
  konsoli (błąd przy ~250 plikach), a 0994 usuwa wszystkie trzy. Nie wiem jeszcze, która jest w grze (spis pokaże) ani czy
  za nią nie czeka inny problem. Jeśli spis pokaże dużo `image`/`other`/`deleting` — kolejna kategoria do zbadania.
- **Pliki z prawem zapisu**: nowe ryzyko semantyki — plik zaparkowany i otwarty ponownie po nazwie; gdy w międzyczasie
  plik zostanie podmieniony pod tą nazwą (zapis „bezpieczny”: nowy plik + rename) — `STATUS_FILE_DELETED` przy następnym
  użyciu tego uchwytu (sprawdzenie i-węzła, jak w 0993). Zapisy w toku: klient pisze własną kopią deskryptora — zapis nie
  ginie. Pozycja pliku odtwarzana jak w 0993 (okno 100 ms dla świeżo pożyczonych). Próba R2.
- **Sekcje danych**: deskryptor sekcji otwierany ponownie przy mapowaniu widoku; widoki już zmapowane nie zależą od
  deskryptora. Obrazy (DLL) bez zmian (0870).
- **Wydajność**: więcej plików może być parkowanych → więcej ponownych `open()` przy intensywnym wczytywaniu (B5).
- Spis jest rzadki (co 64 śledzone otwarcia, ≤ 40 linii), nie ma go w logu, gdy gra otwiera mało plików.
