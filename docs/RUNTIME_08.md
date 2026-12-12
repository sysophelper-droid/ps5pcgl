# Runtime `0.2.0-ps5steam.8` — limit plików tytułu (Batman: Arkham Origins)

[English version](en/RUNTIME_08.md)

Stan: 2026-11-01, **zbudowany i sprawdzony na hoście, niewdrożony**. Na konsoli `0.2.0-ps5steam.7` (A.D. 2044 i blokada
zrzutów działają) i aplikacja `e1643e1b2f7f`. Kontrakt aplikacja ↔ runtime **bez zmian** (aplikacja czyta z linii
`alive` tylko `shown=`; nowe pola są na jej końcu). Wycofanie do `.7` w §4. Poprzednie: [RUNTIME_07.md](RUNTIME_07.md).

## 1. Diagnoza

Batman: Arkham Origins (Steam 209000, UE3, 32-bit) po ~2 min wczytywania: `err:winediag:NtCreateFile Too many open
files, ulimit -n probably needs to be increased` (t=7456, `logs/origins/run1-session-3.log`), zaraz potem
`handle_syscall_fault 0xc0000005` i okno UE3 „Fatal error! ?INT?Version.ID.Unreal?…” (nie odczytał plików lokalizacji).
Serwer Wine działa w procesie tytułu, więc każdy plik, do którego gra ma uchwyt, jest otwarty przez serwer w procesie
tytułu na cały czas życia uchwytu; UE3 trzyma otwarte setki pakietów.

**Limity na PS5 FW 13.60** (pomiary innych, z tytułu na konsoli — nie mierzyliśmy sami):
- tytuł może mieć ok. **256 plików z `open()`**: `open()` tego samego pliku zwraca `EMFILE` po **249** otwarciach, na każdym
  systemie plików i przez surowe wywołanie systemowe (Leonardo Lobato, opis łatki Wine 0993); upstream prospero-win #354
  podaje ~**268** (246 trzymanych + 22 już otwartych; `dup()` nie liczy się, plik liczy się, dopóki jest otwarta
  którakolwiek kopia);
- **`RLIMIT_NOFILE` = 13952** (twardy), odczytywane po podniesieniu jako 12555; podniesienie (także jako root) **nic nie
  zmienia** — `dup()`, potoki i gniazda dochodzą do 12554 deskryptorów. Kopia deskryptora serwera przekazana klientowi
  dzieli otwarty plik, więc nie kosztuje.

Wniosek: punkt (a) — podniesienie miękkiego limitu — nie wystarcza (limit nie jest w `RLIMIT_NOFILE`; Wine i tak podnosi go
w `__wine_main`), zostaje (b) — ograniczenie liczby plików trzymanych przez serwer.

## 2. Co robią inni (rozpoznanie)

| Projekt | Co | Źródło |
| --- | --- | --- |
| prospero-win upstream | **0871**: serwer odkłada (zamyka) deskryptory katalogów ponad 64 otwarte naraz i otwiera je ponownie po nazwie (te same urządzenie i i-węzeł) przy pierwszej potrzebie — .NET/SMAPI; **#354**: wszystkie otwarcia `/dev/null` dzielą jeden deskryptor (jest w v0.2.0); **#356/0870**: zwalnianie deskryptorów widoków obrazów (u nas włączone: `image-view fd release: on`); zgłoszenia #687 (RLCraft, 180 modów) i #741 (Project Zomboid) — ten sam błąd | [#697](https://github.com/mpereiraesaa/prospero-win/pull/697) (larryliu985, `60ca2f7402da`), [#354](https://github.com/mpereiraesaa/prospero-win/pull/354), [#356](https://github.com/mpereiraesaa/prospero-win/pull/356), [#687](https://github.com/mpereiraesaa/prospero-win/issues/687), [#741](https://github.com/mpereiraesaa/prospero-win/issues/741) |
| leolobato/prospero-win (Playden) | **0993**: serwer odkłada pliki tylko do odczytu ponad budżet (klient buforuje pierwsze 48, ok. 48 kolejnych żyje w serwerze, LRU; ponowne otwarcie po nazwie `O_RDONLY`, ten sam i-węzeł, pozycja odtworzona; przy `EMFILE` odkłada wszystko, co może, i ponawia) + tytuł podnosi `RLIMIT_NOFILE` i loguje `PW_WINE64 files nofile_soft=…` | commit [`3926b275`](https://github.com/leolobato/prospero-win/commit/3926b275004661f6c8c0dadcb35278eef37d1fc3) (Leonardo Lobato, 2026-10-30) |
| PC5 (bornaradusin) | ta sama 0993 jako swoja 0073 (bajt w bajt, z atrybucją), wcześniej 0071 (podniesienie `RLIMIT_NOFILE` + log — „nie podnosi liczby plików”), 0018 (czekanie na alert bez deskryptora) | [PC5 patches/prospero-win](https://github.com/bornaradusin/PC5/tree/main/patches/prospero-win) |
| MihawkOS | brak publicznego kodu w tej sprawie | — |

## 3. Zmiany w `.8`

| Łatka forka | Autor (zachowany) | Co | SHA-256 |
| --- | --- | --- | --- |
| `0027-upstream-60ca2f7-server-park-directory-descriptors-pas.patch` | larryliu985 | upstream `60ca2f7402daa8e38e03831d43f2ab02f4fd793e` (#697), `cherry-pick -x`: łatka Wine **0871** (katalogi) — 0993 na niej bazuje; linie testów w `Makefile`/`PUBLICATION_ALLOWLIST.txt` przeniesione w miejsce wspólne z drzewem tytułu (bez `upstream-patches`) | `07a4c43b1758b972641d9f3d6ef49a812a55d45176f700cc32499ef6fab8fb94` |
| `0028-leolobato-3926b27-park-read-only-file-descriptors-past.patch` | Leonardo Lobato | `leolobato/prospero-win` `3926b275004661f6c8c0dadcb35278eef37d1fc3`, `cherry-pick -x`: łatka Wine **0993** (pliki tylko do odczytu, budżet, `WINE_PS5_PARK_FILES`, `WINE_PS5_CACHED_FILES`) + `native/pw_file_limits.c` (tytuł podnosi `RLIMIT_NOFILE` do twardego przed startem Wine) + testy; konflikty tylko w listach plików/dokumentacji | `3e4ffe7024401dfbe2f076901ac37e53e2051392f40fea025c4127e3bee35f16` |
| `0029-ps5steam-the-title-s-descriptors-in-the-alive-line-a.patch` | sysophelper | diagnostyka: `files=<n> fds=<n>` na końcu linii `alive`, spis przy „Too many open files”, szczyty przy końcu gry (`pw_file_census`) | `1a509979923d95178b9ff3c7f5e4a676dd60e23a5e6b288be1006705afcbd8f2` |

Łatki Wine w środku 0027/0028 są bajt w bajt jak u autorów (0871 `d9d21ccf…4209`, 0993 `41d1319b…d0c9`).
Seria Wine: **103** łatki (101 z `.7` + 0871 + 0993), SHA-256 `bdcd4f6115ff7305e6609df93daa5a0d8205ee48bb68b7fc33c6bdea19c8c447`.

**Pierwszy raz wysyłany `x86_64-unix/wineserver.prx`** (0871 i 0993 są w serwerze). Do `.7` pakiet miał serwer z wydania;
nasz zawiera też to, czym serwer tego drzewa różni się od wydania (jak `ntdll.prx` od `.2`). Raport PRX: brak
nierozwiązanych symboli, surowych wywołań i symboli tylko tytułu; `needed` jak dotąd (`libSceLibcInternal`, `libkernel`).

Linie logu sesji (tylko liczby):
- `PW_WINE64 files nofile_soft=… nofile_hard=… after_soft=… after_hard=… get_errno=… set_errno=… park_files=… cached_files=…`
  — przy starcie gry (0028; to jest linia „fd limit” z zadania, w nazwach upstream);
- `PW_WINE64 alive … files=<pliki z open()> fds=<wszystkie>` — co sekundę (`files` to górne oszacowanie: kopia klienta
  deskryptora serwera liczy się tu drugi raz, a w limicie konsoli nie);
- `PW_WINE64 files emfile=<n> open=… dirs=… fds=… fifos=… sockets=… other=… highest=…` — przy „Too many open files” (≤ 5);
- `PW_WINE64 files peak=<pliki> fds_peak=<wszystkie> emfile=<linie>` — przy końcu gry.

## 4. Artefakty, sumy, wdrożenie i wycofanie

| Artefakt | SHA-256 | Uwagi |
| --- | --- | --- |
| `eboot.bin` | `bcd2ef76ba9fb850200c96ff2424f5a7a5df54e186a125943f6df07cd270c9a0` | 170 121 B, build id `80d2dfb2213ec0708adfbf301fdb3c446f5ec038`; nowe importy: `getrlimit`, `setrlimit` (0028), `strstr` (0029) |
| `x86_64-unix/wineserver.prx` (**nowy w pakiecie**) | `e2773c9cf403a41c7a727168785738659aa53277ac76064a1e51d88c6089fdd7` | 782 379 B (wydanie 777 819 B) |
| pozostałe moduły Wine (36) | jak w `.7` | bajt w bajt |
| pakiet `ps5steam-runtime-0.2.0-ps5steam.8.zip` | `57c4bd96b10539d350808d619063d22a37e1b2aaebed0ff7dae3b62daa52f8b5` | 243 320 354 B (628 821 420 B rozpakowane); manifest `1fa5e48522edf79736d3e8417b9b9e7dbbd52690910156c8ebe72f18850ffab5` |
| szablon `ps5steam-template-0.2.0-ps5steam.8.zip` | `bc22acb1bbac089be32ba2bf042257b916d8a2c6b7670fec82f77da6aa7f3a40` | 1 918 plików (treść jak `.7`) |
| lock `UPSTREAM-0.2.0-ps5steam.8.json` (w katalogu pakietu) | `2cae4dd40dd87d5a343b3c65da0d8fe8a955f04327b3353768b381bac2068e15` | |

Powtarzalność: dwie budowy tytułu, dwie `wine-ps5` (te same 37 modułów), dwa `template-overlay`, dwa `package` — sumy
identyczne. Artefakty `.7` (pakiet `92cea7e5…0e54e`) i starsze nietknięte; wejścia budowy `.7`:
`.toolchain/runtime/archive/0.2.0-ps5steam.7-build/`.

1. Za zgodą użytkownika, aplikacja zamknięta, `/usr/bin/python3`: `make deploy-runtime DEPLOY_ARGS=--dry-run`, potem
   `PS5_HOST=$PS5_HOST make deploy-runtime` (z głównego drzewa). Wysyłane: `eboot.bin`, `wineserver.prx`, manifest,
   źródła łatek; szablon `.8` — nowy katalog. Aplikacja bez zmian.
2. **Wycofanie do `.7`**: `/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --lock
   .toolchain/runtime/package/0.2.0-ps5steam.7/UPSTREAM-0.2.0-ps5steam.7.json` (najpierw `--dry-run`) — `eboot.bin` `.7`,
   `wineserver.prx` z wydania, szablon `.7`. Zapis w `PROGRESS.md`.
3. Strojenie bez przebudowy (profil gry): `[debug] env = WINE_PS5_PARK_FILES=0` wyłącza odkładanie plików (`=N` — N plików
   żyje), `WINE_PS5_CACHED_FILES=N`, `WINE_PS5_PARK_DIRECTORIES=0`/`N` — nazwy z łatek autorów.

## 5. Próby na hoście

- Tytuł: testy forka w `build-title.sh` przechodzą; na Macu `test_pw_file_limits` (podniesienie limitu — test autora +
  nasz spis: pliki, katalog, potok, gniazda, `/dev/null`, dziura w numeracji, przerwa), `test_pw_hid_ps5` — OK.
- Wine PS5: `wine ps5 patch series passed: 103 patch(es)`, testy dmem/DualSense/sink/display/pad OK; `host-effect`:
  `server/fd.c` różni się bez `__PROSPERO__` tylko blokami `PS5_PARK_*` (bez definicji na hoście nic się nie kompiluje).
- Nie uruchamiano: `tests/test_wine_directory_handles.py` i `tests/test_wine_file_handles.py` autorów (wymagają Wine hosta
  z serwerem budowanym z `-DPS5_PARK_*`; autorzy: serwer z łatką trzyma ≤ 120 z 1500 plików przy limicie 512).
- Testy projektu: `tests.test_runtime08` (lock, autorzy i pochodzenie, łatki Wine bajt w bajt po SHA-256, tylko
  `wineserver.prx` zmieniony względem `.7`, linie tytułu, dokumenty, artefakty), `tests.test_runtime07`, `tests.test_runtime06`,
  `tests.test_runtime_build`, `tests.test_runtime_deploy`, `tests.test_runtime_prospero` — wyniki w raporcie.
- `runtime_deploy.py --dry-run`: źródła `.8` (2 363 + 1 919) i z `--lock …/UPSTREAM-0.2.0-ps5steam.7.json` `.7`.

## 6. Próby PS5 (jedno pytanie = jedna kontrola)

Batman: Arkham Origins
- B1. Czy gra po wczytywaniu dochodzi do menu głównego bez okna „Fatal error! ?INT?Version.ID.Unreal?”?
- B2. Czy log sesji ma `PW_WINE64 files nofile_soft=… after_soft=…` (jakie wartości?) i **nie ma** `Too many open files`?
- B3. Jaki jest najwyższy `files=` w liniach `alive` i `files peak=…` po wyjściu (zapas do ~250)?
- B4. Czy w grze (pierwsza misja, kilka minut) nie ma zacięć przy wczytywaniu (ponowne otwieranie plików)?

Regresja
- R1. A.D. 2044: czy film intro i gra działają jak na `.7`?
- R2. GRIP: czy cały wyścig bez wysypania, jak na `.7`?
- R3. Czy linia `alive` ma `files=` i `fds=`, a aplikacja nadal rozpoznaje wynik sesji (powrót bez komunikatu o błędzie)?
- R4. Czy klawiatura/mysz USB i blokada zrzutów działają jak na `.7`?

## 7. Pewność i ryzyka

- **Arkham Origins: średnia–wysoka**, że minie błąd plików: to dokładnie przypadek 0993 (UE3 `.upk`, ten sam limit
  zmierzony na FW 13.60 przez autora), z `EMFILE`-ponowieniem jako siatką. Nie wiadomo, czy za nim nie czeka inny problem
  (gra była dotąd tylko do tego miejsca).
- **Wydajność**: plik odłożony to ponowne `open()` + `fstat` + `lseek` przy następnym użyciu; przy wielu aktywnie czytanych
  pakietach (> ~48 + 48) możliwe zacięcia przy wczytywaniu (B4) — strojenie `WINE_PS5_PARK_FILES`/`CACHED_FILES`.
- **Semantyka**: plik skasowany/zastąpiony pod nazwą, gdy był odłożony → `STATUS_FILE_DELETED` przy następnym użyciu; zmiana
  nazwy katalogu wyżej nie jest śledzona (ograniczenia opisane przez autorów; dotyczą tylko plików tylko do odczytu ponad
  budżet).
- **Nowy `wineserver.prx`** (zamiast wydania): pierwszy raz nasz serwer — regresje ogólne (R1–R4) do sprawdzenia;
  wycofanie do `.7` przywraca serwer z wydania.
- `files=` jest górnym oszacowaniem (kopie klienta liczone drugi raz); `fds` zawiera potoki/gniazda, które limitu nie dotyczą.
