# Epic B — instalacja gier Epic (kolejka, manifesty, chunki, aktualizacja, „Sprawdź pliki”)

[English version](en/EPIC_INSTALL.md)

Projekt: `docs/research/DESIGN_H.md` §3 „Instalacja” i §0a (decyzje ostateczne), API: `docs/research/EPIC_RESEARCH.md` §3.
Implementacja: 2026-10-26, noc (`docs/NIGHT_PLAN_2026-10-26.md`, krok 8 / Epic B). Odbiór: `docs/EPIC_INSTALL_VERIFICATION.md`.
Uruchamianie: `docs/EPIC_LAUNCH.md`, zapisy w chmurze: `docs/EPIC_CLOUD.md` ([EPIC_CLOUD.md](EPIC_CLOUD.md)).

## Cel

Gra Epic z biblioteki instaluje się tak jak gra Steam: ta sama kolejka „Pobieranie”, ten sam rekord instalacji,
nośniki, miejsce, wstrzymanie/wznowienie/anulowanie, aktualizacje, „Sprawdź pliki”, przenoszenie i odinstalowanie.
DLC z własnym manifestem instaluje się razem z grą, do jej folderu (decyzja 0a.4, jak Legendary).

## Moduły

| Plik | Rola |
| --- | --- |
| `src/epic_install.c/.h` | Silnik: `assets/v2` (URI manifestów + podpisane zapytanie, SHA-1 manifestu, klucze `secrets`), pobranie manifestu z kolejnych luster CDN (SHA-1 = `hash`), sesja pakietu (plan, równoległe pobieranie chunków, dziennik, weryfikacja SHA-1 plików, zatwierdzenie), „Sprawdź pliki”, usunięcie pakietu |
| `src/epic_store.c` | Zapisany model manifestu `.ps5steam/epic-manifest-<pakiet>.bin` (nazwy, rozmiary, SHA-1, części chunków, SHA-1 treści manifestu; **bez kluczy**); czytany też przez `game_launch.c` |
| `src/epic_games.c/.h` | `epic-games.bin` w katalogu prywatnym (fakty gier z synchronizacji biblioteki: appName, namespace, catalogItemId, build, flagi, `CloudSaveFolder`, filtry, `AdditionalCommandLine`, DLC → gra); `.ps5steam/epic-game.bin` w folderze gry (exe i polecenie z manifestu, flagi EOS, zainstalowane DLC); kopia sesji `EpicSession` |
| `src/download_manager.c` | Zadania Epic w tej samej kolejce (`job_install_epic`, `job_verify_epic`, `check_epic`), gotowość konta per dostawca, teksty błędów z nazwą Epic, `DownloadConfig.epic` |
| `src/steam_cdn.c` | `steam_cdn_create_host`: ten sam klient keep-alive dla dowolnej ścieżki (CDN Epic) |
| `src/epic_library.c`, `provider_epic.c`, `epic_account.c` | Teksty katalogu (`CloudSaveFolder`, `CloudIncludeList`, `CloudExcludeList`, `AdditionalCommandLine`) w arenie biblioteki; zapis `epic-games.bin` przy każdej synchronizacji (usuwany przy wylogowaniu); `epic_account_session` / `epic_account_ready` dla innych wątków |

## Rekord i pliki

- Folder gry: `<nośnik>/ps5pcgamelauncher/games/epic-<n>` (`game_id_stem`), rekord `install.rec` bez zmian formatu:
  jeden „depot” na pakiet — `depot_id` = identyfikator gry pakietu (gra, potem jej DLC), `manifest_gid` = pierwsze
  8 bajtów SHA-1 manifestu (LE, nigdy 0), `build_id` = CRC-32 `buildVersion`.
- `.ps5steam/`: `epic-manifest-<pakiet>.bin`, `epic-journal-<pakiet>.bin` (bajt na chunk + tożsamość manifestu, CRC),
  `epic-stage-<pakiet>/m<indeks % 256>/<indeks pliku>` (staging), `commit-<pakiet>` (ten sam znacznik co Steam:
  `install_commit_pending/clear`), `epic-direct-<pakiet>` (znacznik zapisu bezpośredniego, niżej), `epic-game.bin`.
- Kolejka (`downloads.bin`), skan, odzysk, przenoszenie i usuwanie są wspólne — nie znają formatu Epic.

## Przebieg instalacji / aktualizacji

1. Fakty gry z `epic-games.bin` (brak → `DL_ERR_OFFLINE` z ponowieniem: biblioteka jeszcze niezsynchronizowana).
   Gra wydawcy (`third_party`), DLC albo brak buildu Windows → błąd „Brak plików gry dla systemu Windows”.
2. DLC z własnym buildem Windows (`main_id` = gra) — pakiety po grze, rosnąco.
3. Kopia sesji konta Epic (`DownloadEpicOps.session`) → `assets/v2` dla każdego pakietu (nagłówek `User-Agent:
   UELauncher…`, `Authorization: bearer …`; token czyszczony od razu). DLC odrzucone przez API (403/404) jest
   pomijane z notatką („Pominięto 1 depot bez licencji”) — jego pliki usuwa ta aktualizacja. **401** (token odrzucony:
   wygasł wcześniej albo unieważniony) dla gry lub DLC → wpis czeka jak bez logowania (`DL_ERR_OFFLINE`, ponowienie);
   nigdy „brak licencji” i nigdy usunięcie plików DLC (poprawka przeglądu 2026-10-26).
4. Porównanie gid z rekordem → „aktualne” bez pobierania; inaczej `install_begin` (stan STAGING/UPDATING, flaga FRESH).
5. Manifest z luster po kolei (`queryParams` doklejone, SHA-1 = `hash`, ten sam limit pamięci co Steam).
6. Plan (`epic_manifest_plan`): pliki o tym samym SHA-1, rozmiarze i flagach zostają; konflikty wielkości liter exFAT
   → „Nazwy plików gry nie są obsługiwane na tym nośniku”; ścieżka ≥ 1024 B → to samo; plik w `.ps5steam/…`
   (dowolna wielkość liter — metadane instalacji) → to samo (jak `INSTALL_PLAN_RESERVED` Steama).
7. Pobieranie: do 8 połączeń (`DownloadConfig.connections`), bufory w `DOWNLOAD_BUFFER_BUDGET` i zapasie pamięci,
   rotacja luster na błąd; chunk sprawdzany GUID, rozmiarem okna, SHA-1 (albo rolling hash), AES-GCM gdy ma sekret.
   Części chunka trafiają `pwrite` do plików stagingu wszystkich plików, które go używają (chunk pobierany raz) —
   albo, przy pierwszej instalacji pakietu, wprost do plików gry (**zapis bezpośredni**, niżej).
   Dziennik co 2 s; po awarii ten sam manifest kontynuuje, inny — staging od zera.
   Najwyżej `EPIC_INSTALL_CREATE_SLOTS` (4) wątki naraz są w `open(O_CREAT)` (semafor liczący) — pozostałe w tym czasie
   pobierają i dekodują.
8. Weryfikacja: SHA-1 i rozmiar każdego pliku ze stagingu (przy zapisie bezpośrednim — pliku na miejscu). Zły plik → jego chunki jeszcze raz (najwyżej 3 rundy, potem
   „Pliki gry są uszkodzone” z ponowieniem; liczniki postępu rosną o to, co runda pobiera ponownie). Dziennik bez
   fsync jest tylko przyspieszeniem — weryfikacja jest zabezpieczeniem. Każdy poprawny plik stagingu dostaje `fsync`
   **przed** znacznikiem `commit-<pakiet>` (jak staging Steama).
9. Zatwierdzenie (`commit-<pakiet>`): najpierw usunięcie plików starej wersji (bez tych, które inny pakiet albo
   wariant wielkości liter zachowuje) razem z opustoszałymi folderami — nazwa, która z pliku staje się folderem albo
   odwrotnie, jest wolna; potem rename staging → plik (bez zastępowania na sterownikach bez POSIX: unlink + rename),
   puste pliki, zapis modelu manifestu, rekord, usunięcie znacznika. Pliki zapisane bezpośrednio nie są przenoszone. Przerwane zatwierdzenie jest wznawiane (folder
   „niezaufany”: najpierw „Sprawdź pliki” starego manifestu, jak w Steam); wznowienie **ponownie liczy SHA-1** każdego
   pliku stagingu (nie ufa samej obecności) — zły plik wraca do pobierania zamiast trafić do gry.
10. `epic-game.bin` (exe i polecenie z manifestu gry, skan EOS wszystkich pakietów, lista DLC) → stan INSTALLED.

Linki symboliczne z manifestów (gry na Maca) są pomijane — exFAT ich nie ma, buildy Windows ich nie używają.
Prerekwizyty (`prereq_*`, np. vcredist) są pomijane: runtime ma biblioteki w prefiksie (DESIGN_H §3).

## Zapis bezpośredni (2026-10-28)

Pomiar na konsoli (God of War, ~150 000 małych plików): `/data` tworzy ok. 85 plików/s — każde `open(O_CREAT)` to
60–170 ms w jądrze, niezależnie od układu folderów i liczby wątków (`pwrite` to mały udział). Staging dokładał drugie
~150 000 operacji (rename przy zatwierdzeniu), a 16 wątków w kolejce do `open()` zatrzymywało dysk całej konsoli.

- **Kiedy**: pakiet instalowany pierwszy raz — brak zapisanego manifestu (`previous == NULL`), brak maski naprawy
  (`rewrite`) i rekord gry z flagą `INSTALL_FLAG_FRESH` (anulowanie usuwa wtedy cały folder gry,
  `cleanup_cancelled`). Aktualizacje, naprawy, pakiety z poprzednią wersją i nakładka EOS (bez rekordu) — staging jak dotąd
  (atomowa podmiana).
- **Jak**: każdy plik pakietu pisany od razu pod docelową nazwą (`mkdirs_for` przy braku folderu; nazwy `.ps5steam/…`
  odrzuca plan). Nazwy, które wymienia też inny pakiet tej gry (porównanie bez wielkości liter, jak przy usuwaniu),
  **zostają w stagingu** — zatwierdzenie późniejszego pakietu (DLC po grze) zastępuje je jak wcześniej. Folder stagingu
  powstaje tylko, gdy coś ma do niego trafić.
- **Weryfikacja**: SHA-1 plików na miejscu; zły plik jest usuwany, a jego chunki pobierane ponownie (te same 3 rundy).
  Przy „Pliki gry są uszkodzone” zweryfikowane pliki zostają w folderze (gra nie jest INSTALLED).
- **Zatwierdzenie**: bez rename i bez `mkdirs_for` dla plików zapisanych bezpośrednio; nadal puste pliki, zapis
  manifestu, sprzątanie dziennika/stagingu/znaczników. Wznowione zatwierdzenie (`commit-<pakiet>`) liczy SHA-1 plików na
  miejscu (jak plików już przeniesionych).
- **Wznowienie**: `epic-direct-<pakiet>` (fsync) powstaje przed pierwszym chunkiem nowego przebiegu; dziennik z tym
  znacznikiem wznawia zapis na miejscu, dziennik bez niego (starsza wersja aplikacji, aktualizacja) — staging
  (z migracją starych układów `stage_migrate`). `epic_install_discard` usuwa też znacznik.
- **Diagnostyka**: `depot.stage 65` (czas w `open`) nie obejmuje czekania na semafor; nowe **`69`** = czekanie na wolne
  miejsce tworzenia pliku, promile czasu zapisu. `68` liczy otwarcia plików stagingu i plików na miejscu.
- **Ryzyka**: (1) nowy build opublikowany między wstrzymaniem a wznowieniem pierwszej instalacji — dziennik nie pasuje,
  pliki starego buildu, których nowy nie ma, zostają w folderze (do odinstalowania); (2) wstrzymana/przerwana pierwsza
  instalacja zostawia w folderze gry częściowe pliki (gra nie jest INSTALLED, więc się nie uruchamia); (3) semafor 4 to
  wartość do potwierdzenia na konsoli (`depot.stage 65/69`).

## Aktualizacje i „Sprawdź pliki”

- `download_check_updates` (wszystkie gry po zalogowaniu Epic albo jedna) — `assets/v2` i porównanie gid
  (`DL_UPDATE_AVAILABLE` w szczegółach).
- „Sprawdź pliki”: SHA-1 każdego pliku zapisanego manifestu (pliki nadpisane przez późniejszy pakiet pomijane);
  uszkodzone → stan BROKEN i naprawa: pobierane są tylko chunki uszkodzonych plików (jeżeli CDN ma już nowszy build,
  naprawa jest jednocześnie aktualizacją). Bez konta Epic naprawa czeka (`DL_ERR_OFFLINE`).

## Decyzje nocy (do przeglądu)

0. Przegląd 2026-10-26 (rano): fsync stagingu przed znacznikiem i ponowny SHA-1 przy wznowieniu zatwierdzenia,
   odmowa nazw `.ps5steam/…`, 401 = czekanie na konto, usuwanie przed rename (plik ↔ folder), sprzątanie stagingu bez
   limitu 32 000 plików. Znane ograniczenie: plik ↔ folder działa, gdy stary plik jest w zapisanym manifeście
   (po utracie manifestu instalacja „niezaufana” zgłosi błąd zapisu).

1. Silnik Epic jest **osobny** od `install_session_*` Steama (pliki zamiast chunków Steam), ale rekord, kolejka,
   nośniki, odzysk, przenoszenie i usuwanie są wspólne. Powód: model Epic (okna 1 MiB współdzielone przez wiele plików,
   SHA-1 tylko okna i całego pliku) nie pasuje do weryfikacji per chunk w `install_store`.
2. Fakty gry w pliku `epic-games.bin` czytanym na żądanie (nie w pamięci): ~0,6 MB dla 5 000 gier zamiast stałej tablicy.
3. Brak zapytania o rozmiar przed instalacją Epic (manifest bywa duży) — szczegóły pokazują „Rozmiar nieznany”, miejsce
   jest sprawdzane po pobraniu manifestu.
4. Format `secrets` w `assets/v2` niepotwierdzony [Z]: przyjmujemy obiekt `{guid: klucz}` i tablicę obiektów.
5. Odpowiedzi 429/5xx `assets/v2` i CDN → ponowienie z wykładniczym odstępem kolejki (jak Steam CDN).
6. Diagnostyka: `depot.failed 4230` (kod silnika), `4231` (brak faktów), `4232` (DLC pominięte, status HTTP),
   `4233` (assets: status/kod), `4234` (ostatni błąd chunka: HTTP albo `EPIC_CHUNK_E_*`); bez nazw, appName i tokenów.

Nakładka EOS (2026-10-26) instaluje się tym samym silnikiem jako pakiet 1 w `<katalog prywatny>/epic-overlay` — opis: [EPIC_LAUNCH.md](EPIC_LAUNCH.md) „Nakładka EOS”.
