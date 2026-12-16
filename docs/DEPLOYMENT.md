# Wdrażanie na PS5

[English version](en/DEPLOYMENT.md)

Na konsoli przechowujemy **maksymalnie dwie ostatnie wersje payloadów PS5 PC Game Launcher** (dawniej PS5Steam;
wpisy pldmgr `ps5steam…` sprzed pozycji 67 liczą się do tego samego limitu, nowe mają prefiks `ps5pcgl…`).
To stałe wymaganie użytkownika. Instalator, aktualizator, diagnostyka i sondy
korzystają ze wspólnego limitu w `scripts/ps5.py`; nie mają osobnych pul.

Przed wysłaniem nowego pliku skrypt usuwa najstarszy zakończony payload,
jeśli na konsoli są już dwie wersje. Najpierw sprawdza lokalną kopię ELF
i jej SHA-256, następnie tożsamość zdalnego wpisu. Po usunięciu sprawdza listę
pldmgr ponownie; dopiero wtedy wysyła nową wersję. Nie powstaje chwilowo trzeci
wpis. Powtórne uruchomienie tego samego pliku nie tworzy dodatkowej kopii.

Automatyczne usuwanie obejmuje wyłącznie własne wpisy zapisane w lokalnym
rejestrze, z potwierdzonym kompletnym logiem i zakończeniem z kodem 0.
Jeśli najstarsze uruchomienie nie ma takiego potwierdzenia, zmieniła się suma
pliku lub wpis jest niejednoznaczny, wdrożenie zatrzymuje się przed wysyłką.
Potwierdzenie zakończenia payloadu nie oznacza odbioru funkcji aplikacji.

Kopie do odtworzenia oraz rejestr znajdują się na Macu w
`.toolchain/pldmgr-uploads/`. Pozostałe payloady użytkownika, zainstalowany
kafelek aplikacji i dane konta nie podlegają temu usuwaniu. Aktualizator
zastępuje pliki jednej aplikacji pod jej dotychczasowym kafelkiem. Po sprawdzeniu
nowego pakietu usuwa starsze pliki ze swojej ścisłej przestrzeni nazw
`.ps5steam-old-<build>-<indeks>`, zachowując jedną poprzednią kopię pakietu.
Nie usuwa podobnie nazwanych plików użytkownika. Dowiązanie lub błąd usuwania
nie wycofuje już sprawdzonej aktualizacji (decyzja użytkownika z 2026-10-24):
aplikacja pozostaje w nowej wersji, a zdarzenie `install.prune_failed` (WARN)
oznacza, że starsza kopia mogła chwilowo pozostać. Dowiązania nie są nigdy usuwane
ani podążane. Nie jest to raportowane jako udane sprzątanie.

Weryfikacja bez konsoli: `tests/test_payload_retention.py` sprawdza kolejne
wdrożenia, wspólny limit, kopie odzyskiwania, ręczne usunięcie wpisów przez
użytkownika oraz odmowę niepewnego usuwania i dodania trzeciej wersji.
`tests/test_update.py` sprawdza także usuwanie starszych kopii pakietu,
zachowanie jednej kopii, plików użytkownika, wycofanie po błędzie podmiany
oraz ostrzeżenie (bez wycofania) po błędzie sprzątania.

## Rano 2026-10-26: wdrożenie z rebrandingiem (pozycja 67, `docs/REBRAND.md`)

Pierwszy start nowej wersji **przenosi dane**: `/data/ps5steam` → `/data/ps5pcgamelauncher` (sesje Steam/Epic,
cache, profile, gry z `/data`), `/data/ps5steam-runtime` → `/data/ps5pcgamelauncher-runtime`, a odwołania w profilach
i rejestrach prefiksów prospero-win są przepisywane. To jedno `rename` na tym samym systemie plików — bez kopiowania
~100 GB gier. USB: `/mnt/usbN/ps5steam` → `/mnt/usbN/ps5pcgamelauncher` przy wykryciu nośnika. Title ID `PPSA99587`
bez zmian (ten sam kafelek, to samo przyznanie `/data`). Kolejność (każdy krok za zgodą, interaktywnie):

0. **Kopia sesji (zalecana):** menedżerem plików skopiuj pliki z `/data/ps5steam` **bez** `games/` (np. na USB).
   Gry nie są kopiowane — zmiana nazwy ich nie przepisuje.
1. **Pliki gbe trybu steamclient** (wysyłka zaplanowana na rano, krok 1 planu nocy) — **przed** aktualizacją aplikacji,
   do starego katalogu, który aplikacja zaraz przeniesie w całości:
   `dist/console-upload-gbe-steamclient/UPLOAD.txt` (cel `/data/ps5steam-runtime/runtime/gbe/release-2026_09_27/`).
   `make deploy-runtime` wybiera katalog sam: nowy, jeśli już istnieje, inaczej stary, gdy tylko on jest
   (`runtime_deploy.runtime_folder`, ta sama reguła co aplikacja); po migracji wysyła do nowego.
2. **Aktualizacja aplikacji:** `/usr/bin/python3 scripts/native_app.py update --host $PS5_HOST` (build CPU `e7dff6e5d8b7`
   z pozycją 67 albo nowszy z bramki końcowej — dziennik nocy;
   aktualizator `1799fc728a95` z bramki rozpoznaje pakiet `2b92a15a6c33` — ostatnio wdrożony, `.toolchain/deployed/PPSA99587`,
   kopia do wycofania w `dist/known-good/2b92a15a6c33/`; nowy `param.json`
   ma nazwę „PS5 PC Game Launcher” — nazwa na Home może się odświeżyć dopiero po ponownym skanie/restarcie).
3. **Pierwszy start z kafelka = migracja** (przed jakimkolwiek wątkiem roboczym; gra nie może wtedy działać — na PS5
   start aplikacji i tak zamyka runtime). W logach (`make capture` / zbiór logów aktualizacji) oczekiwane:
   `rebrand.stage 3` (migracja), `10` (runtime przeniesiony), `20`/`21` (liczba profili/rejestrów), `runtime.stage 101`,
   pole `app` = `ps5pcgamelauncher`, powiadomienie „PS5 PC Game Launcher v<wersja>” (do 1.2.19: „… ELF dziala! Build …”).
   `rebrand.stage 91` = zmiana nazwy nieudana: aplikacja działa na starym katalogu i ponowi przy następnym starcie;
   `90` = oba katalogi istnieją (nic nie ruszone, używany nowy; powiadomienie startowe o tym mówi).
4. **Sprawdzenie:** biblioteka Steam bez QR, konto Epic bez logowania, zainstalowane gry widoczne i „Zainstalowano”,
   start jednej gry (profil generowany na nowej ścieżce `Z:\data\ps5pcgamelauncher\games\…`), USB z grami (jeśli
   podłączony: `rebrand.stage 30`), `/data/ps5steam` i `/data/ps5steam-runtime` już nie istnieją.
5. **Wycofanie** (gdyby coś poszło źle): `docs/REBRAND.md` → „Wycofanie” (poprzednia wersja + zmiana nazw katalogów
   menedżerem plików **przed** jej uruchomieniem).

## Rano 2026-10-27: kafelek na Home (ponowna rejestracja, `docs/REBRAND.md`)

Każdy krok za zgodą, interaktywnie; systemowy Python (`/usr/bin/python3`). Warunki: SMP działa (inne kafelki widoczne),
aplikacja **zamknięta** (PS → zamknij), migracja 67 wykonana (`/data/ps5pcgamelauncher` istnieje).

1. **Nowa ikona w pakiecie:** zwykła aktualizacja z bramki nocy (`native_app.py update --host $PS5_HOST`) — pakiet ma
   nową `icon0.png` („PS5” w monitorze, „PC GAME LAUNCHER”). Oczekiwane: `install.update_ready 8`. Kafelek na Home
   **nadal stary** (spodziewane). Dopiero po udanej aktualizacji `.toolchain/deployed` ma nowy pakiet, z którego budowany
   jest payload rejestracji.
2. **Próba łagodna:** `/usr/bin/python3 scripts/native_app.py reregister --mode meta --host $PS5_HOST`. Oczekiwane:
   `install.stage 901 8`, `905 N` (N ≤ 6), powiadomienie „Metadane kafelka odswiezone…”. Pełny restart konsoli (nie
   tryb spoczynku), sprawdzić kafelek.
3. **Jeśli nazwa nadal stara:** aplikacja zamknięta, `reregister --mode full --host $PS5_HOST` (do 3 min). Oczekiwane:
   `910 2`, `911 8`, `912 0`, ewentualnie `914` (odtworzone pliki pakietu — zgłosić), `916`, `905`. Kafelek na chwilę
   znika i wraca. Jeśli Home nadal pokazuje starą nazwę — restart konsoli.
4. **Sprawdzenie po:** start z kafelka, biblioteka Steam bez QR, konto Epic bez logowania, gry „Zainstalowano”, start
   kafelka gry psfwd (cel `PPSA99587`), `/data/ps5pcgamelauncher` nietknięty.
5. **Wycofanie:** `reregister --mode restore` (stare metadane z kopii; po `full` sensowne tylko dla plików pakietu).
   Kafelka brak po `full`: odczekać ~15 s (skan SMP), ponownie uruchomić payload ShadowMountPlus, w ostateczności restart
   konsoli. Pakiet uszkodzony mimo odtworzenia: `restore` (z `package-<n>.bak`), a gdy folderu nie ma —
   `native_app.py install`. Kopie: `/data/ps5pcgl-reregister/` (do usunięcia ręcznie po udanej próbie).

Testy hosta: `tests/test_reregister.py` (prawdziwy payload z katalogami w folderze tymczasowym i fałszywym API SMP).

## Pakiet aplikacji PPSA99587 (8 plików)

Instalator, aktualizator i naprawa przenoszą stały zestaw (`native_app.PACKAGE_FILES`, w kolejności publikacji):
`eboot.bin`, `sce_module/libc.prx`, `sce_sys/icon0.png`, `lapy.elf`, `psfwd/eboot.bin`,
`psfwd/sce_module/libc.prx`, `psfwd/launcher.elf`, `sce_sys/param.json` (metadane zawsze ostatnie).

- `lapy.elf` — helper Lapy zbudowany dla PPSA99587 (`scripts/runtime_build.py lapy` →
  `.toolchain/runtime/lapy/PPSA99587/lapy.elf`); `src/main.c` wysyła go do elfldr, aby przyznać `/data`.
  Build sprawdza SHA-256 z `third_party/prospero-win/UPSTREAM.json` (`build.lapy.helper_sha256`) i zgodność
  `lapy-manifest.json` (suma, `helper_build_id`, tytuł). Brak pliku = błąd buildu ze wskazówką.
- `psfwd/` — szablon kafelka (`eboot.bin`, `sce_module/libc.prx`) i `launcher.elf` z
  `third_party/ps5-forwarder-format/template`; sumy z jego `UPSTREAM.json` muszą być równe stałym
  `PSFWD_*_SHA256` w `src/psfwd_tile.h` (to samo sprawdza aplikacja przy tworzeniu kafelka).
- Identyczne treści są osadzane raz (`libc.prx` występuje dwa razy) — `write_install_data`/`write_update_data`.

Instalator tworzy `sce_sys`, `sce_module`, `psfwd`, `psfwd/sce_module`; po błędzie usuwa tylko to, co sam utworzył.

Aktualizator rozpoznaje poprzedni pakiet po **rozmiarze i SHA-256** każdego pliku (osadzone są tylko sumy,
nie stare bajty), a nowe pliki porównuje bajt po bajcie po zapisie i po publikacji. Pliki nowe w pakiecie
(przy przejściu z pakietu 4-plikowego: `lapy.elf`, `psfwd/…`) muszą na konsoli nie istnieć albo być identyczne
z nowymi (np. wcześniejsza ręczna kopia przez FTP) — inna treść odrzuca całą aktualizację bez zmian. Brakujące
katalogi (`psfwd`, `psfwd/sce_module`) powstają przed publikacją; dowiązanie w ścieżce jest odrzucane. Po błędzie
podmiany wycofanie usuwa dodane pliki i utworzone katalogi, przywraca kopie `.ps5steam-old-<build>-<indeks>`
(indeksy 0–7; od wersji 1.0.0 pakiet ma 10 plików — doszły `sce_sys/pic0.dds` i `pic1.dds`, tło na Home — więc indeksy 0–9).
Sukces: `install.update_ready 8`, od 1.0.0 `install.update_ready 10`.

### Pliki bez zmian (O18, od 1.4.5)

Plik poprzedniego pakietu, którego bajty są takie same jak nowego (ten sam rozmiar i SHA-256 kopii z tego komputera, a manifest
zainstalowanego pakietu — `files_sha256` z `.toolchain/deployed/PPSA99587/manifest.json` — podaje tę samą sumę), nie jest
osadzany: jego wiersz w `update_data.h` ma `data = NULL` (`write_update_data`, lista w `kept_files` w `update-build-info.json`).
Aktualizator sprawdza taki plik na konsoli jak każdy inny (rozmiar + SHA-256 przed zmianą czegokolwiek i ponownie na końcu)
i zostawia go tylko wtedy, gdy jest zwykłym plikiem z jednym dowiązaniem i ma taki sam tryb jak po zapisie. Zarówno przy
sprawdzaniu, jak i zapisie obowiązuje tryb `0755` dla plików `.bin`, `.elf`, `.prx`, `.sprx` i `0644` dla pozostałych.
Zachowanie pliku pomija zapis, `rename` i kopię `.ps5steam-old-…`. Inny tryb, drugie dowiązanie albo inna treść odrzucają całą
aktualizację. `native_app.py update --full` zapisuje wszystkie pliki. Zainstalowane pliki poprzedniego pakietu nadal muszą
pasować do zaufanej kopii. Jeśli ostatnie sprawdzenie wykryje zmianę, aktualizator wycofa opublikowane pliki.
Pomijanie działa tylko z manifestem `deployed`, z poprawnymi sumami i bez `--full` (`installed_digests`). Sukces:
`install.update_ready 10` z `error` = liczba plików zostawionych (np. 9 przy zmianie samego `eboot.bin`).

Pomiar (2026-12-15, `2ca39e81fe12` → `7996b31a076d`, oba 1.4.4): osadzone 42 743 457 B → 32 740 563 B (−10,0 MB); na konsoli
zapisywane 52,3 MB → 32,7 MB; zostawione 9 z 10 plików (wszystko poza `eboot.bin`). Ścieżka wydania (`native_app.py release`, zip
z pełnym pakietem) i samoaktualizacja w aplikacji (`app_update.c`) bez zmian.

## Pakiet `.pkg` (od wersji 1.0.0)

Do dystrybucji dla innych osób: `python3 scripts/native_app.py pkg` buduje aplikację bez hosta logów i pakuje ją do
`dist/pkg/PS5-PC-Game-Launcher-<wersja>.pkg` (debug fPKG, instalowany menedżerem pakietów z jailbreaka). Szczegóły, wymagania
i ograniczenia (ten sam Title ID co instalacja folderowa): [PACKAGING.md](PACKAGING.md). Numer wersji: [VERSIONING.md](VERSIONING.md).

## Rozmiar wysyłki pldmgr

Największy ELF potwierdzony na konsoli przez pldmgr 0.6.3: **8 107 664 B** (aktualizator `007cd38f1389`,
2026-10-24, `.toolchain/pldmgr-uploads/`). `ps5.send_pldmgr` zapisuje zdarzenie `pldmgr.upload.size`
(`bytes`, `within_confirmed`) i ostrzega powyżej tej wartości, ale nie odmawia; przerwana wysyłka kończy się
błędem bez uruchomienia. Limit dwóch wersji payloadów obowiązuje bez zmian.

| Payload (CPU, `eboot.bin` 5 350 399 B) | Poprzednio | Teraz (8 plików) |
| --- | --- | --- |
| aktualizator | 10 761 872 B (stary + nowy pakiet, niepotwierdzone) | **7 190 328 B** (sumy starego pakietu, w granicy potwierdzonej) |
| instalator | 6 780 160 B | 7 189 888 B |
| naprawa | — | 7 189 760 B |

Pomiar 2026-10-25: `prospero-clang -Werror` z pakietem z `dist/PPSA99587` + towarzyszami, względem
`.toolchain/deployed/PPSA99587` (`0ce624ec5da3`). Wariant GPU (`eboot.bin` ~29,7 MB) daje ~31,5 MB — poza
potwierdzonym zakresem; przy błędzie wysyłki: FTP plików `dist/PPSA99587/` do `/data/homebrew/PPSA99587/`.

## Runtime na konsoli (`make deploy-runtime`)

`scripts/runtime_deploy.py` wysyła przez FTP konsoli (ftpsrv, port **2121**; zftpd: `PS5_FTP_PORT`/`--port`),
a gdy FTP odrzuca połączenie — przez menedżer plików 8888 (niżej, „Bez FTP: menedżer plików 8888”):

| Źródło (host) | Cel (PS5) |
| --- | --- |
| `.toolchain/runtime/package/<wersja>/ps5steam-runtime-<wersja>.zip` | `/data/homebrew/PPSA99995/` (prospero-win, eboot naszego forka) i `/data/ps5pcgamelauncher-runtime/runtime/gbe/<tag>/` |
| `.toolchain/runtime/template-build/<rodzina>-template-<wersja>.zip` (`ps5pcgl` od `.37`, `ps5steam` wcześniej) | `/data/ps5pcgamelauncher-runtime/runtime/template/<wersja>/` (szablon prefiksu) |

Korzeń zipów to `ps5steam/runtime/...` (artefakty sprzed pozycji 67 i do `.36`) albo `ps5pcgl/runtime/...` (od `0.2.0-ps5pcgl.37`,
[REBRAND.md](REBRAND.md)); `console_name` mapuje każdy na katalog runtime
konsoli: `/data/ps5pcgamelauncher-runtime`, a dopóki istnieje tylko `/data/ps5steam-runtime` (aplikacja jeszcze nie
przeniosła danych) — na stary (`report["runtime_dir"]`, komunikat w logu).

```sh
make deploy-runtime DEPLOY_ARGS=--dry-run                 # tylko sprawdzenie źródeł, bez konsoli
PS5_HOST=$PS5_HOST make deploy-runtime DEPLOY_ARGS=--dry-run   # + listing konsoli, bez zapisu
PS5_HOST=$PS5_HOST make deploy-runtime                    # wysyłka (~806 MB, 3653 pliki)
```

Uruchamiać **`/usr/bin/python3`** (domyślne `PYTHON_SYSTEM` w Makefile): Python z Homebrew nie ma uprawnienia
macOS „Sieć lokalna” (`Errno 65`); skrypt ostrzega przy innym interpreterze. Działa na Pythonie 3.9.

- Źródła: SHA-256 zipów z `package.json`/`SHA256SUMS`, eboot forka z `UPSTREAM.json` (`fork.eboot_sha256`),
  każdy element zipa zgodny z manifestem (`ps5steam-runtime.json`, `gbe.json`, `template.json`), tylko pliki
  zwykłe w dozwolonych katalogach. Szablon nie jest powtarzalny: inna suma niż `reference_zip_sha256` to tylko informacja.
- Wznawianie: mniejszy plik zdalny jest dosyłany od przesunięcia (`REST`; bez obsługi — pełna wysyłka),
  zerwane połączenie = ponowne połączenie i wznowienie (`--retries`, domyślnie 3), przerwany przebieg kończy
  następne uruchomienie. Plik o właściwym rozmiarze jest sprawdzany (SHA-256 z pobrania) albo pomijany, jeśli jego
  suma została już potwierdzona dla tej konsoli (`.toolchain/runtime/deploy-state.json`; `--recheck` sprawdza ponownie).
- Weryfikacja po każdej wysyłce: rozmiar (`SIZE`/listing) i SHA-256 ponownie pobranego pliku (`--verify sha`,
  domyślnie; `--verify size` szybciej, ale nie wykryje innej treści o tym samym rozmiarze). Niezgodność = jedna
  ponowna pełna wysyłka, potem błąd.
- Bity wykonywania: `SITE CHMOD 755` dla plików `exec` z manifestu/zipa (24: `eboot.bin`, `sce_module/libc.prx`,
  `*.prx`, …). Serwer bez `SITE CHMOD`: ostrzeżenie; aplikacja naprawia je sama (`runtime_check` z `REPAIR_EXEC`).
- Manifesty są wysyłane na końcu; nic na konsoli nie jest usuwane ani przemianowywane (stare pliki innych wersji
  zostają). Jeden wyjątek zapisu poza zipem: po zweryfikowanym wgraniu samodzielnego runtime'u (PPSA99995) manifest drugiej
  rodziny z wcześniejszego wgrania (`ps5steam-runtime.json` po `.37`, `ps5pcgl-runtime.json` po powrocie na `.33`) jest
  nadpisywany krótką notatką `{"retired": …}`, której aplikacja nie bierze za manifest (`retire_manifests`). Hasło FTP tylko przez `--password-env NAZWA` (domyślnie anonimowo), nigdy w logu.
- ShadowMountPlus: po wysyłce runtime skrypt pyta `POST /api/v1/games` na `PS5_HOST:10101`; brak wpisu →
  `manual/add {"path":"/data/homebrew/PPSA99995"}` + `scan` (jedno zgłoszenie, bez ponawiania, wpis z inną
  ścieżką nie jest ruszany). API SMP jest udokumentowane jako `127.0.0.1:10101` — czy słucha też na adresie LAN,
  **nie sprawdzono** (konsola wyłączona 2026-10-25). Gdy nie odpowiada, skrypt wypisuje to i kończy się sukcesem;
  wtedy ręcznie: SMP sam skanuje `/data/homebrew` (co ~15 s na 13.60) — po chwili kafelek PPSA99995 powinien być
  na Home; jeśli nie, ponownie uruchomić payload ShadowMountPlus (skan przy starcie). Aplikacja rejestruje
  w SMP tylko kafelki gier (PPSA99200–99899), nie runtime.

Testy hosta: `tests/test_runtime_deploy.py` (lokalny fałszywy serwer FTP: MLSD/LIST, REST, zerwane i uszkodzone
transfery, brak `SITE CHMOD`; fałszywy menedżer plików HTTP; fałszywe API SMP; uruchomienie `/usr/bin/python3`),
`tests/test_update.py`, `tests/test_installer.py`, `tests/test_payload_retention.py` (rozmiar wysyłki).

### Bez FTP: menedżer plików 8888

Gdy FTP na konsoli jest wyłączony (2026-10-28 runtime `.4` wgrano doraźnym skryptem przez menedżer plików),
`runtime_deploy.py` wysyła **ten sam plan** przez webowy menedżer plików konsoli (HTTP, port **8888**): te same
źródła i sumy, manifesty na końcu, SHA-256 każdego pliku z ponownego pobrania, ten sam `deploy-state.json`
(klucz `host:port FTP` — sumy potwierdzone przez FTP obowiązują też przez HTTP i odwrotnie), rejestracja SMP.

```sh
PS5_HOST=$PS5_HOST make deploy-runtime                                      # auto: FTP, odrzucony -> HTTP 8888
PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http DEPLOY_ARGS=--dry-run  # tylko HTTP, listing bez zapisu
PS5_HOST=$PS5_HOST make deploy-runtime TRANSPORT=http                       # wysyłka przez menedżer plików
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST --transport http --http-port 8888
```

`--transport auto` (domyślnie; `PS5_TRANSPORT`) próbuje FTP i przechodzi na HTTP **tylko** przy odrzuconym
połączeniu (`ConnectionRefusedError`; przekroczenie czasu to błąd, nie zmiana transportu); `ftp`/`http` wymusza jeden.
Port: `--http-port` / `PS5_HTTP_PORT` (domyślnie 8888). Raport ma `transport: ftp|http`.

Żądania jak strona menedżera (`main.js`; źródła serwera: `.toolchain/reference/web-file-manager/`):

| Operacja | Żądanie |
| --- | --- |
| listing | `GET /api/list?path=` → `{"ok", "entries":[{"name","type":"d"/"-"/"l"…,"mode":st_mode&07777 (dziesiętnie),"size"}]}`; 404 = brak katalogu |
| katalog | `POST /api/mkdir?path=<rodzic>&name=<nazwa>` (serwer nadaje 0777) |
| wysyłka | `POST /api/upload/prepare` (formularz `path, src, total, count=1, rels, sizes, overwrite=1`) → `task_id`; `POST /api/upload-file` (surowe ciało, nagłówki `X-WFM-Task-ID`, `X-WFM-Path`/`X-WFM-Rel` zakodowane URI, `X-WFM-Size`, `X-WFM-Overwrite: 1`); `POST /api/upload/finish?task_id=` |
| rozmiar | `HEAD /fs?path=` (`Content-Length`; raz porównany z listingiem, przy niezgodności zawsze listing) |
| SHA-256 | `GET /fs?path=` |
| tryb wykonywania | `POST /api/chmod` (formularz `paths`, `mode=0755` — **cztery cyfry**, `recursive=0`) → zadanie; `GET /api/tasks` do stanu `done`/`failed` |

- Gdy na konsoli trwa jakiekolwiek zadanie, serwer odpowiada `409 another task is running` (listing, `/fs`,
  `mkdir`, `prepare`, `chmod`): skrypt ponawia takie żądanie do `max(60 s, 4 × --timeout)`. Nie uruchamiać w tym
  czasie kopiowania/rozpakowywania w przeglądarce.
- Brak wznawiania od przesunięcia (API nie ma offsetu): częściowy plik po zerwaniu jest wysyłany **od nowa w całości**
  (w raporcie dalej `resume`). Zerwana wysyłka: `/api/cancel?id=` + `/api/upload/finish` (jak `main.js`), ponowne
  połączenie i ponowienie (`--retries`); przerwany przebieg kończy następne uruchomienie.
- 4xx przy `prepare` (np. 403 brak uprawnień) kończy wdrożenie od razu (`odrzucil zapis …`), bez ponawiania.
- Bity wykonywania: pliki wysłane przez menedżer dostawały na konsoli tryb z bitami `x` (w `.4` wszystkie
  26 plików `exec` przeszło kontrolę `mode & 0755` z listingu); po każdej wysyłce pliku `exec` skrypt i tak woła
  `/api/chmod 0755`. Doraźny skrypt z 2026-10-28 wysyłał `mode=755` (trzy cyfry → `400 invalid permission mode`),
  co dało trzy „połączenie przerwane … (HTTPError)” w `logs/runtime04/deploy-wfm.txt` — ponowienie zastało plik
  z właściwą sumą i trybem z listingu. Trwały transport wysyła `0755`.
- Nic nie jest usuwane ani przemianowywane (`/api/delete`, `/api/rename` nieużywane).
- Nie potwierdzono na konsoli (wyłączona przy implementacji): `Content-Length` w odpowiedzi `HEAD /fs` (jest
  zabezpieczenie listingiem) i nazwy stanów zadania poza `failed` (zadanie znikające z `/api/tasks` → kontrola trybu
  w listingu).

## Aktualizacja runtime 0.2.0-ps5steam.1 → 0.2.0-ps5steam.2 ręcznie (FTP)

`0.2.0-ps5steam.2` zmienia tylko `ntdll.prx` (poprawka pamięci #688, docs/RUNTIME_BUILD.md
„Moduły Wine PS5”). Zamiast pełnej wysyłki (`make deploy-runtime`, ~806 MB) wystarczy folder z
różnicą: `python3 scripts/runtime_build.py upload-dir --since 0.2.0-ps5steam.1 --out
dist/console-upload-runtime2` — kroki w `dist/console-upload-runtime2/UPLOAD.txt`:

1. zmiana nazwy `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.1` →
   `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.2` (te same pliki szablonu; aplikacja
   szuka szablonu w katalogu wersji runtime);
2. wgranie `data/` folderu do `/data` (nadpisanie): `homebrew/PPSA99995/win/wine/lib/wine/x86_64-unix/ntdll.prx`,
   `homebrew/PPSA99995/ps5steam-source/SOURCE.txt`, `homebrew/PPSA99995/ps5steam-source/upstream/0001-upstream-083d450-….patch`,
   na końcu manifesty `homebrew/PPSA99995/ps5steam-runtime.json` i
   `ps5steam-runtime/runtime/template/0.2.0-ps5steam.2/template.json`.

Bez zmiany nazwy: `dist/console-upload-runtime2-full-template` (`--template full`, cały szablon, 341 MB).
Aplikacja przy starcie gry sprawdza pliki względem obu manifestów; prefiksy gier ze stemplem `.1`
odświeżają się z szablonu `.2`.

## Aktualizacja runtime 0.2.0-ps5steam.2 → 0.2.0-ps5steam.3 ręcznie (FTP / menedżer plików)

`0.2.0-ps5steam.3` dodaje natywny DualSense (`mode = dualsense`, docs/RUNTIME_BUILD.md „DualSense”):
nowy `eboot.bin`, `ntdll.prx`, `xinput1_3.prx` i moduły PE `ntdll.dll`, `xinput1_3.dll` (i386,
x86_64), `wow64win.dll` (x86_64); szablon to te same pliki pod nową wersją. Folder:
`python3 scripts/runtime_build.py upload-dir --since 0.2.0-ps5steam.2 --out dist/console-upload-runtime3`
— kroki w `dist/console-upload-runtime3/UPLOAD.txt`:

1. zmiana nazwy `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.2` →
   `/data/ps5steam-runtime/runtime/template/0.2.0-ps5steam.3`;
2. wgranie `data/` folderu do `/data` (nadpisanie, 13 plików): `homebrew/PPSA99995/eboot.bin`,
   `ps5steam-source/0004-…`, `0005-…`, `SOURCE.txt`, `win/wine/lib/wine/{x86_64-unix/ntdll.prx,
   x86_64-unix/xinput1_3.prx, x86_64-windows/ntdll.dll, x86_64-windows/xinput1_3.dll,
   x86_64-windows/wow64win.dll, i386-windows/ntdll.dll, i386-windows/xinput1_3.dll}`, na końcu
   `homebrew/PPSA99995/ps5steam-runtime.json` i `ps5steam-runtime/runtime/template/0.2.0-ps5steam.3/template.json`.

Prawa 755 dla `eboot.bin`, `ntdll.prx`, `xinput1_3.prx` (aplikacja naprawia je sama). Gdy konsola ma
jeszcze `.1`: najpierw kroki `.1 → .2` albo `upload-dir --since 0.2.0-ps5steam.1`.

## Aktualizacja runtime 0.2.0-ps5steam.3 → 0.2.0-ps5steam.4 (`make deploy-runtime`) i wycofanie

`0.2.0-ps5steam.4` (opis i próby: [RUNTIME_04.md](RUNTIME_04.md)) zmienia `eboot.bin`, dodaje moduły Wine
(`winedmo.prx`, `winegstreamer.prx`, `winegstreamer.dll`, nowe `dnsapi.dll`), Wine Mono, licencje, `prefix-media.reg`
i `prefix-dotnet.reg`, a szablon ma **nową treść** (VKD3D-Proton, `winegstreamer.dll`, `Microsoft.NET`, scalone
rejestry) — zmiana nazwy katalogu szablonu (`upload-dir`) nie wystarczy. Wysyłka całości:

```sh
make deploy-runtime DEPLOY_ARGS=--dry-run                       # źródła .4: 2345 + 1919 plików, bez konsoli
PS5_HOST=$PS5_HOST make deploy-runtime DEPLOY_ARGS=--dry-run    # + listing konsoli
PS5_HOST=$PS5_HOST make deploy-runtime                          # wysyłka (runtime ~670 MB, szablon ~369 MB)
```

Pliki już potwierdzone dla tej konsoli (`deploy-state.json`) i niezmienione są pomijane. Szablon `.4` trafia do
nowego katalogu `…/runtime/template/0.2.0-ps5steam.4/`; katalog `.3` zostaje (do wycofania). Przed pierwszym startem
gry aplikacja sprawdza pakiet i szablon (`runtime.stage 101`); przy pierwszym starcie gry z prefiksem `.3` odświeża
`drive_c/windows` (`runtime.stage 403`) i raz scala rejestry (`runtime.stage 855`: media 0 scalono / 1 już było / 2 błąd, dotnet 4 / 5 / 6).
Aplikacja z obsługą możliwości `media`/`dotnet` (scalanie `prefix-*.reg`) musi być wdrożona razem z runtime `.4`;
starsza aplikacja ignoruje te pliki (filmy działają wtedy tylko w prefiksach nowych gier).

**Wycofanie do `.3`** (pakiet `.3`, szablon `.3` i lock `.3` zostają na hoście):

```sh
/usr/bin/python3 scripts/runtime_deploy.py --host $PS5_HOST \
    --lock .toolchain/runtime/package/0.2.0-ps5steam.3/UPSTREAM-0.2.0-ps5steam.3.json
```

To nadpisuje `eboot.bin`, moduły i manifest `ps5steam-runtime.json` wersji `.3` (szablon `.3` jest już na konsoli,
pliki potwierdzone są pomijane). Pliki dodane w `.4` (np. `winegstreamer.prx`, Wine Mono bez zmian) zostają, ale
manifest `.3` ich nie wymienia ani nie deklaruje `media`/`dotnet`; prefiksy już scalone zachowują wpisy rejestru
(nieszkodliwe: `.3` nie ma dekodera, gra dostaje ten sam błąd co przed `.4`). Gra uruchomiona po wycofaniu odświeży
`drive_c/windows` z szablonu `.3` (zmiana wersji), co przywraca wbudowane `d3d12.dll` w `system32`/`syswow64`.

## Układ pakietu runtime na konsoli (poprawka 2026-10-25)

Od pozycji 67 (2026-10-26) nazwy to `/data/ps5pcgamelauncher-runtime` i `/data/ps5pcgamelauncher`; poniższy opis
z 2026-10-25 dotyczy dawnych nazw. Aplikacja zmienia nazwę `/data/ps5steam-runtime` przy pierwszym starcie; jeśli
system odmówi (katalog utworzony przez FTP należy do innego użytkownika — `EPERM`/`EACCES`), aplikacja dalej czyta
stary katalog (`rebrand.stage 12`), a `runtime_deploy.py` wysyła do tego, który istnieje.

Wspólny pakiet (szablon prefiksu Windows, gbe_fork) leży w **`/data/ps5steam-runtime/runtime/`**
(`template/<wersja>/`, `gbe/<tag>/`), a nie w `/data/ps5steam`. `/data/ps5steam` jest prywatnym
katalogiem aplikacji i musi zostać utworzony przez samą aplikację po przyznaniu `/data`: katalog
utworzony wcześniej przez FTP lub menedżer plików należy do innego użytkownika i aplikacja nie może go
przejąć (EACCES), a `/download0` po przyznaniu jest tylko do odczytu (EROFS).
`scripts/runtime_deploy.py` mapuje elementy `ps5steam/...` archiwów na `ps5steam-runtime/...`.
Przy ręcznym wgrywaniu (menedżer plików) pliki pakietu muszą być czytelne dla aplikacji — na konsoli
z jailbreakiem sprawdza się `chmod -R 777 /data/ps5steam-runtime` (tak ustawiono przy pierwszej próbie).
