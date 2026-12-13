# Magazyn instalacji gier — zadania 43, 44 (plikowe), 45 (plikowe), 47 (WP-A)

[English version](en/INSTALL_STORE.md)

Status: zaimplementowane i przetestowane na hoście (APFS + obrazy exFAT).
Próby PS5 — z użytkownikiem (weryfikacja).
Moduł: `src/install_store.{h,c}` (+ reguły nazw i `statfs` z `src/storage_targets.c`).
Bez sieci i bez mbedTLS (własny strumieniowy SHA-1 tylko do integralności), więc kompiluje
się we wszystkich wariantach. Wszystkie bufory przez `memory_budget`; brak sekretów
(klucze depotów nie są nigdy zapisywane — manifest przechowujemy już z odszyfrowanymi nazwami).

## Układ na nośniku

```
<cel>/ps5pcgamelauncher/games/steam-<appid>/        katalog gry (jedyny usuwany przy deinstalacji)
  …pliki gry…
  .ps5steam/
    install.rec            rekord instalacji (CRC-32, atomowa podmiana)
    install.rec.tmp/.bak   tylko przejściowo
    manifest-<depot>.bin   zainstalowany manifest (model PS5MANI1, bez kluczy)
    journal-<depot>.bin    dziennik fragmentów pobierania/aktualizacji
    verified-<depot>.bin   bitmapa fragmentów zweryfikowanych (SHA-1) - obok dziennika, od 2026-10-25
    check-<depot>.bin      punkt kontrolny przerwanego „Sprawdź pliki” (≤ 24 h)
    commit-<depot>         znacznik trwającego zatwierdzania
    skipped.bin            depoty, których klucza Steam odmówił (bez licencji) - dla danego buildu
    staging/<depot>-<i>    kopia robocza pliku i z manifestu (do czasu zatwierdzenia)
```

Nazwa `.ps5steam` (bez względu na wielkość liter) jest zarezerwowana — manifest z takim
pierwszym elementem ścieżki jest odrzucany (`INSTALL_PLAN_RESERVED`).

## Formaty (little-endian, CRC-32 IEEE w ostatnich 4 bajtach całego pliku)

**`install.rec`** — 2124 B: `"PS5INST1"`, wersja 1 @8, rozmiar 2124 @12, appid @16, stan @20,
id nośnika @24, flagi @28 (`MOVING`=1, `MOVED`=2), `moved_from` @32, build @36,
ostatni błąd @40, liczba depotów @44, utworzono UTC @48, zmieniono UTC @56,
rozmiar na dysku @64, 64 × 32 B depotów @72 (`depot`, zarezerwowane 0, `manifest_gid`
zainstalowany, `target_gid` docelowy, rozmiar). Wersja > 1 → `ENOTSUP` i nigdy nie jest
nadpisywana (także przy innym rozmiarze); uszkodzenie → `EBADMSG`. Zapis: `.tmp` +
`fsync` + `rename`; sterownik odmawiający zastąpienia pliku → usunięcie starego `.bak`
(pozostałość przerwanej podmiany), `rec→.bak`, `tmp→rec`, usunięcie `.bak` (odczyt spada
na `.bak`, gdy `rec` brak/uszkodzony). Pozostałe pliki (dziennik, manifest, kopie robocze)
przy odmowie: `unlink` celu + `rename` — przerwanie w tym oknie kosztuje najwyżej ponowne
pobranie (stan nie jest `INSTALLED`, dopóki rekord nie zostanie zapisany).

**`journal-<depot>.bin`** — `"PS5JRNL1"`, wersja 1, nagłówek 64 B, depot, liczba plików,
gid docelowy, liczba fragmentów, liczba ukończonych, długość bitmapy, **flagi @44**
(bit 0 = „bitmapa zweryfikowanych jest w `verified-<depot>.bin`”; bajty 44..63 były zerami
w buildach do `0e41925d7608` włącznie, a tamte buildy ich nie czytają); potem bitmapa
ukończonych fragmentów (indeks fragmentu w manifeście = per plik przez `chunk_first`).
Rozmiar i układ pliku się nie zmieniły (64 B + bitmapa + CRC), więc starszy build wczytuje
dziennik nowego i odwrotnie. Zapis atomowy przy zamknięciu sesji i, gdy `flush_every` = 0,
po 1024 fragmentach, 32 MiB danych albo 2 s od poprzedniego zapisu (co pierwsze; jawne
`flush_every` = co tyle fragmentów), **zawsze po `fsync` danych** — bit oznacza dane trwale
zapisane w kopii roboczej. `fsync` jest więc wsadowy (nie per fragment).

**`verified-<depot>.bin`** — `"PS5JVER1"`, wersja 1, nagłówek 64 B jak w dzienniku (depot,
liczba plików, gid, liczba fragmentów, liczba zweryfikowanych @36, długość bitmapy), bitmapa
fragmentów zweryfikowanych, CRC. Brak pliku przy fladze = nic nie jest zweryfikowane. Zapisywany
**zawsze przed** dziennikiem (w `session_sync` po `fsync` danych, przy punktach kontrolnych
weryfikacji i przed zatwierdzaniem); usuwany razem z dziennikiem po zatwierdzeniu. Starsze
buildy go ignorują (i zweryfikują wtedy wszystko same).

**`manifest-<depot>.bin`** — `"PS5MANI1"`, nagłówek 96 B (depot, zaszyfrowane nazwy, gid,
czas utworzenia, rozmiary, liczby plików/fragmentów, rozmiar napisów), tablica plików
(48 B: offset nazwy, offset celu dowiązania lub 0xFFFFFFFF, rozmiar, flagi, `chunk_first`,
`chunk_count`, SHA-1 treści), tablica fragmentów (40 B: SHA-1, Adler-32, offset,
rozmiar, rozmiar skompresowany), napisy z NUL. Odczyt sprawdza CRC, limity
(`STEAM_MANIFEST_MAX_*`), offsety, reguły nazw i układ fragmentów.

## Stany

`NONE → STAGING → DOWNLOADING → VERIFYING → INSTALLED`;
aktualizacja/naprawa: `INSTALLED → UPDATING → VERIFYING → INSTALLED`;
`BROKEN` — zatwierdzanie przerwane błędem (ponowne `finish` dokańcza) lub ustawione przez
wywołującego po „Sprawdź pliki”; `REMOVING` — trwa usuwanie (dokańcza `install_recover`).
„Zainstalowano” pojawia się wyłącznie po weryfikacji SHA-1 każdego zapisanego fragmentu
i po zatwierdzeniu wszystkich depotów (`install_record_complete`). Teksty UI:
`install_state_text` (Brak instalacji, Przygotowanie, Pobieranie, Weryfikacja plików,
Zainstalowano, Aktualizacja, Instalacja uszkodzona, Usuwanie).

## Przepływ dla menedżera pobierania (WP-D)

```c
storage_target_probe(&target);                               // nośnik nadal READY
install_begin(target.games, appid, target.id, depots, n, &rec); // targety gid; brakujące depoty → do usunięcia
for each depot (także rec.depots z target_gid==0 → pusty SteamManifest {depot_id})
  install_manifest_load(game, depot, &prev);                  // 0 / 1 brak
  install_plan_build(&manifest, have ? &prev : NULL, NULL, game, target.block_size, &plan[i]);
install_plans_check(plans, n);                               // ta sama ścieżka w dwóch depotach: wygrywa późniejszy
                                                             // (wpis wcześniejszego = SHADOWED); plik vs katalog = kolizja
for each plan:
  install_session_open(game, &plan, 0, &s);                   // dziennik, miejsce, stan
  install_session_reuse(s, &cancel);                          // kopie lokalne (weryfikowane SHA-1)
  while (install_session_next(s, &cursor, &chunk) == 1) {     // tylko brakujące
     CDN → steam_chunk_process → install_session_write_chunk(s, chunk, data, size);
  }
  rc = install_session_finish(s, &cancel);  // 1 → znów next/write (fragmenty do ponowienia)
  install_session_close(s);
```

- `write_chunk` przyjmuje wyłącznie zdekompresowany fragment o właściwym rozmiarze i
  Adler-32 (`EBADMSG` w przeciwnym razie). Sesja nie jest wielowątkowa — zapis z jednego
  wątku (lub pod blokadą wywołującego).
- `-1/ENOSPC` z `write_chunk`/`flush`: fragment i dziennik są już zapisane — wstrzymać
  pobieranie; ponowne otwarcie sesji odmówi przed zapisem czegokolwiek, dopóki brakuje
  miejsca. Kontrola przy otwarciu i przy każdym `flush`: pozostałe bajty fragmentów +
  „nadwyżka” niedokończonych plików `WRITE` (zaokrąglenie do jednostki alokacji z `statfs`,
  dziury plików rzadkich i pliki bez fragmentów — exFAT nie ma plików rzadkich) + kopie
  dowiązań + 64 MiB zapasu. Nadwyżka pliku przestaje się liczyć, gdy zapisano jego ostatni
  fragment (licznik per plik, O(1) na fragment). Plany bez zapisu (tylko usunięcia) nie
  wymagają zapasu.
- Współbieżność: `install_recover`, `install_remove` i `install_move` też są „piszącymi” —
  `install_recover` uruchamiać przy starcie i po zmianie `generation` **zanim** zostaną
  wznowione sesje/przenoszenia (inaczej mógłby usunąć kopię trwającego przenoszenia).
- Odłączenie USB: `flush`/`finish` sprawdzają, że katalog gry ma ten sam `st_dev/st_ino`
  co przy otwarciu (`ENXIO`), zapis do odłączonego woluminu kończy się `EIO`. Przed
  `install_begin`/`session_open` wywołujący **musi** sprawdzić nośnik (`storage_target_probe`),
  bo po odłączeniu pusty `/mnt/usbN` przyjąłby zapisy na dysk systemowy.
- Wznowienie po restarcie/przerwaniu sieci: ten sam przepływ; dziennik zgodny z depotem
  i gid jest wczytywany, niezgodny/uszkodzony → kopie robocze depotu są czyszczone.

## Plan (`install_plan_build`)

Sprawdza manifest docelowy: reguły nazw exFAT/Windows dla każdego elementu, długość
pełnej ścieżki (katalog gry + nazwa < 1024 B), zarezerwowane `.ps5steam`, układ fragmentów
(posortowane po offsecie, rozłączne, w granicach pliku, 1 B–16 MiB, zakresy w tablicy,
żaden fragment nie należy do dwóch plików), kolizje bez wielkości liter (także plik
użyty jako katalog nadrzędny innego wpisu). Każdy błąd = odrzucenie całego planu z
`error`/`error_file`/`name_error` (`install_plan_error_text`) — nic nie jest zapisywane.

Między depotami (przegląd fali 4): ścieżka (bez wielkości liter) zapisywana przez kilka depotów
pochodzi z **późniejszego** depotu (DepotDownloader, STEAM_DEPOT_PROTOCOL.md 1.2 krok 7) — wpis
wcześniejszego dostaje akcję `INSTALL_FILE_SHADOWED` (nie jest pobierany, stage'owany ani
liczony do rozmiaru; `install_plan_shadow` robi to samo względem niezmienionego depotu bez planu),
a `install_verify_layered` sprawdza depot bez ścieżek zapisanych przez późniejsze depoty. Plik w
jednym depocie i katalog o tej nazwie w drugim pozostaje kolizją (`EEXIST`).

Przerwany commit: od pierwszej zmiany plików gry (usunięcia, rename) do zapisu rekordu z nowym
manifestem istnieje znacznik `.ps5steam/commit-<depot>` (`install_commit_pending`/`_clear`). Dopóki
istnieje, zapisane manifesty nie opisują folderu: menedżer pobierania weryfikuje poprzednie
manifesty przed planem (pliki `KEEP` nie są wtedy ufane), a anulowanie oznacza grę jako uszkodzoną
zamiast przywracać starą wersję. Flaga rekordu `INSTALL_FLAG_FRESH` oznacza pierwszą, jeszcze nie
ukończoną instalację (anulowanie usuwa folder, także gdy część depotów jest już zatwierdzona).
`install_move` przyjmuje `keep_free` (np. rezerwa konsoli 6 GB na `/data`).

Akcje plików: `KEEP` (ta sama nazwa, rozmiar i SHA-1 treści lub identyczna lista
fragmentów; nieuszkodzony wg raportu weryfikacji), `WRITE`, `DIRECTORY`,
`LINK_COPY`, `LINK_SKIP`. Fragmenty plików `WRITE` są kopiowane z poprzedniej instalacji,
gdy ten sam SHA-1 i rozmiar występuje **w dowolnym pliku depotu** (źródło sprawdzane
SHA-1 przy kopiowaniu; zły → pobranie), inaczej pobierane. Usuwane są pliki poprzedniego
manifestu bez dokładnego odpowiednika nazwy. `required_bytes` = suma pełnych plików
`WRITE`/kopii dowiązań zaokrąglonych do bloku + metadane (szczyt zajętości: kopie robocze
współistnieją ze starymi plikami do zatwierdzenia).

Polityka dowiązań (exFAT nie ma dowiązań): cel względny wewnątrz depotu wskazujący zwykły
plik manifestu → kopia treści (`LINK_COPY`); cel bezwzględny, z literą dysku, wychodzący
poza depot, na katalog lub nieistniejący → pominięcie (`LINK_SKIP`, liczone). Dowiązanie
nigdy nie jest tworzone na dysku.

Naprawa („Sprawdź pliki”): `install_verify` → raport; `install_plan_build(m, m, &raport, …)`
— nienaruszone pliki `KEEP`, w uszkodzonych dobre fragmenty kopiowane lokalnie, złe
pobierane.

## Weryfikacja bez ponownego haszowania (2026-10-25, próba ETS2 na konsoli)

Na konsoli `finish` czytał i haszował ponownie cały depot (34,7 GB Euro Truck Simulator 2) bez
postępu w UI, a przerwanie zaczynało od zera. Teraz dane sprawdzone przy pobraniu nie są
czytane drugi raz.

**Reguła.** Fragment `c` nie jest odczytywany przed zatwierdzeniem wtedy i tylko wtedy, gdy:

1. ma bit ukończenia w dzienniku (dane zapisane i `fsync` przed zapisem dziennika),
2. ma bit „zweryfikowany” — ustawiany wyłącznie dla bajtów, których SHA-1 wywołujący
   porównał z manifestem w pamięci **tuż przed** `pwrite` tych samych bajtów
   (`install_session_write_verified` po `steam_chunk_process`; kopie lokalne
   `install_session_reuse` — bufor haszowany przed zapisem) albo które `finish` odczytał z
   dysku i sprawdził; zwykłe `install_session_write_chunk` zeruje bit;
3. jego kopia robocza istnieje i obejmowała koniec fragmentu przy otwarciu sesji
   (`staged_check`: brak pliku albo za krótki plik → bity czyszczone, fragment pobierany
   ponownie) i przed dociągnięciem rozmiaru w `finish`; po przerwanym zatwierdzaniu
   (znacznik `commit-<depot>`) zamiast kopii roboczej liczy się plik już przeniesiony na miejsce.

Bajty poza fragmentami (dziury, ogon) są czytane zawsze, rozmiar jest zawsze dociągany. Pozostałe
fragmenty są haszowane jak dotąd (SHA-1, błędne → ponowne pobranie).

**Dlaczego to jest bezpieczne przy awarii.** Bit „zweryfikowany” trafia na dysk tylko w
`verified-<depot>.bin`, który jest zapisywany po `fsync` wszystkich kopii roboczych i **przed**
dziennikiem; na dysku liczy się tylko razem z bitem ukończenia z dziennika (koniunkcja przy
wczytaniu). Fragment zapisany po ostatnim `fsync` nie ma bitu ukończenia na dysku, więc rozerwany
zapis (utrata zasilania w trakcie `pwrite`) zawsze kończy się ponownym pobraniem — nie trzeba
weryfikować „ostatnich N fragmentów”. Odwrotna kolejność (najpierw dziennik) mogłaby ogłosić
bity ukończenia bez bitów weryfikacji — to tylko powoduje haszowanie, nigdy zaufanie. Fragment
już zweryfikowany zapisywany ponownie niezweryfikowanymi danymi najpierw traci bit w pliku
(`sidecar_save` przed `pwrite`). Utrata pliku albo jego długości (wpis katalogu/rozmiar nie
utrwalony mimo `fsync` danych) wychodzi przy otwarciu sesji (reguła 3). Zostają przypadki spoza
modelu: ciche uszkodzenie nośnika po `fsync` i zmiana plików w `.ps5steam/staging` przez kogoś
innego — tak jak Steam, nie wykrywamy ich przed zatwierdzeniem; wykrywa je „Sprawdź pliki”, które
zawsze czyta i haszuje wszystko.

**Dzienniki starszych buildów** (`0e41925d7608` i wcześniejsze — plik bez flagi @44, bez
`verified-*.bin`): w tamtym kodzie bit ukończenia był ustawiany wyłącznie dla danych sprawdzonych
SHA-1 w pamięci (`steam_chunk_process` przed `install_session_write_chunk` w menedżerze pobierania,
SHA-1 bufora w `install_session_reuse`) i zapisywany dopiero po `fsync` — czyli dokładnie
gwarancja bitu „zweryfikowany”. Taki dziennik jest więc przyjmowany z bitami zweryfikowanymi =
ukończonymi (`install.stage 21`) i reguła 3 nadal obowiązuje. Na konsoli częściowo pobrany ETS2
(depot 227301, wszystkie fragmenty pobrane, stan `VERIFYING`) po aktualizacji: przy otwarciu sesji
sprawdzane są tylko obecność i długości kopii roboczych, `finish` czyta jedynie bajty poza
fragmentami (zwykle zero), potem zatwierdza — sekundy zamiast ponownego odczytu 34,7 GB.
Pierwszy zapis dziennika nowym buildem dodaje flagę i plik `verified-*`; powrót do starego buildu
nadal wczytuje dziennik (jedynie zweryfikuje wszystko jeszcze raz).

**Punkty kontrolne i przerwanie.** Fragmenty sprawdzone przez `finish` dostają bit od razu
(także w pliku częściowo sprawdzonym); `verified-<depot>.bin` jest zapisywany co 256 MiB
odczytu, przy przerwaniu (`ECANCELED`, `install.stage 19`) i przed zatwierdzaniem. Ponowne `finish`
czyta tylko resztę. Anulowanie jest sprawdzane przed każdym fragmentem i co ≤ 1 MiB odczytu,
w zatwierdzaniu przed każdym plikiem i co 64 KiB kopii dowiązania. Przerwane zatwierdzanie
(znacznik zostaje, stan wraca do `DOWNLOADING`/`UPDATING`, nie `BROKEN`) kończy następne `finish`.

**Postęp.** `install_session_set_progress` (oraz `InstallVerifyOptions.progress`,
`install_move_ex`): faza `INSTALL_PROGRESS_REUSE/VERIFY/COMMIT/CHECK/MOVE` i bajty zrobione/łącznie
tej fazy, wywołanie na każdy blok ≤ 1 MiB albo fragment/plik (wywołujący ogranicza częstotliwość
wyświetlania). Weryfikacja: łącznie = bajty fragmentów bez bitu + bajty poza fragmentami;
zatwierdzanie: rozmiary przenoszonych plików i kopii dowiązań; przenoszenie gry: bajty gry
(połowa przy kopiowaniu, połowa przy odczycie kontrolnym).

**„Sprawdź pliki”** (`install_verify_ex` z `checkpoint=1`) zawsze czyta i haszuje każdy bajt, ale
jest wznawialne: `check-<depot>.bin` (`"PS5CHK01"`: depot, gid, liczby plików/fragmentów, klucz
późniejszych warstw, następny plik, liczniki, bitmapy uszkodzeń, czas zapisu; CRC) co 256 MiB i
przy przerwaniu; pasujący punkt młodszy niż 24 h jest kontynuowany od następnego pliku
(`install.stage 20`), zakończone sprawdzenie go usuwa, anulowanie w menedżerze pobierania też
(`install_verify_discard`). Pliki sprawdzone przed przerwą nie są czytane drugi raz.

**Bufory.** Odczyty weryfikacji i przenoszenia blokami 1 MiB (64 KiB, gdy brak pamięci).

## Zatwierdzanie (`install_session_finish`)

1. Zapis dziennika (`fsync`, `verified-*`, dziennik); jeśli brakuje fragmentów → 1.
2. Stan `VERIFYING`; każda kopia robocza (lub plik już zatwierdzony w przerwanym
   wcześniej `finish`) jest dociągana do rozmiaru i sprawdzana według reguły wyżej: SHA-1
   fragmentów bez bitu „zweryfikowany”, zera poza fragmentami. Błędy → bity wyczyszczone,
   stan wraca do pobierania, wynik 1.
3. Usunięcia (pliki, potem katalogi od najgłębszych, potem puste katalogi nadrzędne
   usuniętych plików). Plik o starej pisowni, który na systemie bez rozróżniania wielkości
   liter jest tym samym i-węzłem co nowy plik, nie jest usuwany.
4. `rename` kopii roboczych na miejsce (z tworzeniem katalogów, bez podążania za
   dowiązaniami; katalog/dowiązanie w miejscu pliku usuwane), katalogi z manifestu,
   kopie dowiązań.
5. Zapis manifestu, usunięcie dziennika, `verified-*` i kopii roboczych, rekord (gid zainstalowany,
   rozmiar, `INSTALLED` gdy wszystkie depoty gotowe).

Każdy krok jest idempotentny — przerwanie w dowolnym miejscu (testowane symulowaną utratą
zasilania przy kolejnych `write/fsync/rename/unlink/mkdir`) kończy się poprawną instalacją
po ponownym uruchomieniu. Błąd w kroku 4 → `BROKEN` + `last_error`; ponowne `finish`
dokańcza.

## Usuwanie, przenoszenie, skan

- `install_remove(games_root, appid, cancel)`: wyłącznie `steam-<appid>`; najpierw rekord
  `REMOVING` (przy pełnym dysku zapis w miejscu), potem zawartość bez `.ps5steam`, na końcu
  metadane i rekord. Nie podąża za dowiązaniami (usuwa samo dowiązanie, także gdy
  dowiązaniem jest katalog gry), nie przechodzi na inny system plików (`EXDEV`), głębokość
  ≤ 64. Przerwanie → `install_recover` dokańcza.
- `install_move(from, to, appid, cancel)`: tylko gra `INSTALLED`; miejsce = zaokrąglony rozmiar
  drzewa + 64 MiB; kopia z rekordem `STAGING|MOVING`; każdy plik (także pliki zapisane przez
  grę w katalogu instalacji i zapisane manifesty) kopiowany z SHA-1 źródła i ponownym
  odczytem kopii; z `.ps5steam/` przechodzi wszystko poza rekordem instalacji i stanem sesji
  (dzienniki, staging, `check-`/`commit-`/`epic-direct-`, `*.tmp`) — także `epic-game.bin`,
  `gog-game.bin` i zapisane manifesty Epic/GOG (od 1.4.2; wcześniej gra Epic/GOG po
  przeniesieniu nie startowała). Błąd `readdir` przerywa kopię; inwentarz kopii (pliki,
  bajty) musi się zgadzać z kopiowanym; potem prywatna transakcja `move-<id>.txn`
  (`install_store_set_private_dir`, menedżer pobierania: `state_dir` na `/data`), rekord celu
  `INSTALLED|MOVED`, rekord źródła `REMOVING`, usunięcie źródła, wyczyszczenie `MOVED`, usunięcie
  transakcji. Awaria przed przełączeniem → `install_recover` usuwa niepełną kopię (źródło
  nietknięte); po przełączeniu → dokańcza usunięcie źródła. Korzeń gier i folder nad nim muszą
  być prawdziwymi katalogami (`root_safe`, `lstat`): dowiązanie → `ELOOP` przy instalacji,
  przenoszeniu, skanie i usuwaniu.
- `install_scan(targets, …)`: katalogi `steam-<appid>` (kanoniczny zapis liczby, bez
  dowiązań) na celach `READY`/`READ_ONLY`, do 100 000 wpisów na katalog; brak lub
  uszkodzony rekord → stan `BROKEN` z `record` 1/−1.
- `install_recover(targets, …)`: wznawia `REMOVING`, usuwa niepełne kopie przenoszenia,
  kończy przełączone przeniesienia (duplikat na `moved_from`) — tylko z prywatną transakcją,
  która wskazuje te same nośniki, i przy zgodnym inwentarzu kopii; rekord na nośniku
  (niezaufany: można go przygotować na PC) nigdy sam nie usuwa gry z innego nośnika.

## Diagnostyka

`install.stage` (`result` = kod etapu, `error` = agregat ≤ 1 000 000) i `install.error`
(`result` = kod etapu, `error` = `errno`). Bez appid, nazw i ścieżek.

| Kod | Etap | `error` w `install.stage` |
| --- | --- | --- |
| 1 | `install_begin` | liczba depotów |
| 2 | plan | liczba plików do zapisu |
| 3 | otwarcie sesji | liczba fragmentów do zapisu |
| 4 | kopie lokalne | liczba źródeł zamienionych na pobranie |
| 5 | weryfikacja przed zatwierdzeniem | fragmenty (lub fragmenty do ponowienia) |
| 6 | depot zatwierdzony | liczba depotów |
| 7 | gra zainstalowana | liczba depotów |
| 8 / 9 | usuwanie start / koniec | 0 |
| 10 / 11 | przenoszenie start / koniec | 0 (1 = źródło do dokończenia) |
| 12 | skan | liczba wpisów |
| 13 | odzyskiwanie | liczba operacji |
| 14 | „Sprawdź pliki” | uszkodzone fragmenty |
| 15 | dziennik odrzucony (inny manifest/uszkodzony) | 0 |
| 16 | brak miejsca | wolne MiB |
| 17 | zatwierdzanie (rename) | liczba plików |
| 18 | weryfikacja przed zatwierdzeniem: fragmenty do odczytu (bez bitu „zweryfikowany”) | fragmenty |
| 19 | punkt kontrolny weryfikacji zapisany przy przerwaniu | fragmenty zweryfikowane / pliki „Sprawdź pliki” |
| 20 | „Sprawdź pliki” wznowione z punktu kontrolnego | numer pliku |
| 21 | dziennik starszego buildu przyjęty (bity ukończenia = zweryfikowane) | 0 |
| 22 | utracone kopie robocze przy otwarciu sesji (fragmenty do ponownego pobrania) | fragmenty |

Przerwanie (`ECANCELED`) weryfikacji, kopii lokalnych i „Sprawdź pliki” nie jest już zgłaszane
jako `install.error` (to nie błąd).

## Depoty bez licencji (`skipped.bin`, 2026-10-25, Trine 2 na konsoli)

`install_skipped_save/_load`: `"PS5SKIP1"`, wersja 1, liczba, build aplikacji, identyfikatory
depotów (CRC) — depoty, których klucza Steam odmówił (DLC, językowe, opcjonalne, z innej aplikacji),
żeby sprawdzanie aktualizacji i kolejne instalacje tego samego buildu nie pytały o nie znowu
(nowy build próbuje raz jeszcze). `install.rec` się nie zmienia (pole `reserved` depotu nadal musi
być 0 — stare buildy odrzuciłyby rekord), stare buildy plik ignorują; przenoszenie gry go kopiuje.

## Limity i znane braki

- Zakresy: pliki ≤ 200 000, fragmenty ≤ 2 000 000 (kontrakt manifestu), fragment ≤ 16 MiB,
  ścieżka < 1024 B, głębokość drzewa ≤ 64. Pamięć planu ≈ 9 B/plik + 4 B/fragment,
  sesji ≈ 4,25 B/fragment + bufory 64 KiB.
- Zgodność wielkości liter: patrz [STORAGE_TARGETS.md](STORAGE_TARGETS.md) (proste
  odwzorowanie). Na systemach bez rozróżniania wielkości liter istniejący katalog zachowuje
  dotychczasową pisownię (jak NTFS/Steam).
- Ten sam fragment występujący wielokrotnie w nowym manifeście jest pobierany osobno dla
  każdego wystąpienia (bez kopiowania z już zapisanej kopii roboczej).
- `UserConfig`/`VersionedUserConfig` (flagi 1/2): traktowane jak zwykłe pliki (nadpisywane
  przy aktualizacji) — zachowanie Steam niepotwierdzone (raport depotów §4.5).
- Przeniesienie a zmiana portu USB: id celu wynika z gniazda, więc przeniesienie
  zakończone na innym porcie niż `moved_from` nie zostanie automatycznie rozpoznane jako
  duplikat (skan pokaże dwie kopie `INSTALLED`).
- `install_manifest_release` zwalnia bloki `files`, `chunks`, `strings` — zgodne z
  `steam_manifest_free`, jeśli WP-B alokuje dokładnie te trzy bloki przez `memory_alloc`.

## Noc 2026-11-15: L2

[STEAM_INSTALL_L2.md](STEAM_INSTALL_L2.md): `.ps5steam/options.bin` (`install_options_*`: DLC wyłączone, ścieżka steamapps; CRC,
podmiana atomowa, kopiowany przy przenoszeniu), `install_manifest_spell` (jedna pisownia folderów, `install.stage 23`),
`install_plan_keep` (usuwany depot nie kasuje ścieżek innego depotu).
