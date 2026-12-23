# Pobieranie runtime'u przez aplikację

[English version](en/RUNTIME_FETCH.md)

Stan: **zaimplementowane i sprawdzone na hoście 2026-12-13** (`src/release_fetch.c`, `src/runtime_fetch.c`, przypięcie
`src/runtime_pin_data.h`, `scripts/runtime_build.py publish`; testy `tests/test_runtime_fetch.py` 28/28, ASan/UBSan, commit
`93b17d6`). Od 1.4.2 także szablon prefiksu Wine (§11; testy 35/35). Na konsoli — niesprawdzone (RUNTIME_FETCH_VERIFICATION.md). Plan:
NIGHT_PLAN_2026-12-13.md etap 1a; tło: research/RUNTIME_PRIVATE.md,
[RELEASE.md](RELEASE.md) („Przed pierwszym wydaniem”, poz. 3).

## 1. Cel

Prywatny runtime Wine (`0.2.0-ps5steam.36`) działa wewnątrz tytułu aplikacji `PPSA99587`: host `/app0/pw.bin` startuje z
folderu aplikacji, a pliki runtime'u leżą w `/data/ps5pcgamelauncher-runtime/pw-<wersja>/`. Po wydaniu publicznym użytkownik
nie wgrywa runtime'u z Maca — aplikacja pobiera go sama z wydania GitHuba `runtime-0.2.0-ps5steam.36`:

- bez tytułu `PPSA99995` i bez osobnego kafelka (runtime to tylko pliki na `/data`);
- `pw.bin` **nie** jest w zipie runtime'u — jedzie w zipie aplikacji (`PPSA99587/pw.bin`, `native_app.py release`);
- wersja i suma zipa są **przypięte w buildzie** aplikacji: aplikacja pobiera dokładnie ten jeden plik i niczego nie wybiera
  z listy wydań;
- od 1.4.2 drugim przypiętym zasobem tego samego wydania jest **szablon prefiksu Wine** (`ps5pcgl-template-<wersja>.zip`,
  §11) — bez niego żadna gra nie startuje.

W UI (opis ogólny; szczegóły integracji jeszcze się zmieniają): grupa „Runtime” w Ustawieniach (od 1.4.3: wiersz stanu z wersją, pod nim „Pobierz runtime”, „Napraw (pełne sprawdzenie)”, przerwanie i ponowne uruchomienie),
pytanie o pobranie przy „Graj”, gdy runtime'u brak, oraz ponowne uruchomienie aplikacji po instalacji runtime'u.

## 2. Przypięcie (`src/runtime_pin_data.h`)

Plik generuje `python3 scripts/runtime_build.py publish` (nie edytować ręcznie). Test
`test_app_pin_matches_the_runtime_the_app_launches` pilnuje, że przypięta wersja to `PS5PCGL_PRIVATE_RUNTIME_VERSION`
z `src/runtime_prospero.h`; inaczej zadanie kończy się `RUNTIME_FETCH_E_PIN`.

| Pole | Wartość (`.36`) |
| --- | --- |
| `RUNTIME_PIN_VERSION` | `0.2.0-ps5steam.36` |
| `RUNTIME_PIN_ZIP` | `ps5pcgl-runtime-0.2.0-ps5steam.36.zip` |
| `RUNTIME_PIN_ZIP_SIZE` | 374 019 138 B |
| `RUNTIME_PIN_ZIP_SHA256` | `d1939ef846086269206494a8bf5397340b79af2856f48db2d9ba0dd681977d37` |
| `RUNTIME_PIN_MANIFEST_SHA256` | `29225a1afa1ec67402febd71e3790b39ac32b7dcee6c880700a9f358c65313ba` (`ps5steam-runtime.json` bez wpisu `pw.bin`) |
| `RUNTIME_PIN_GBE` / `RUNTIME_PIN_GBE_SHA256` | `release-2026_09_27` / `af77ddf711fa80662b16f9179ebfdc3dabf23753d2c84a26a9862feee9fb42f9` (`gbe.json`) |
| `RUNTIME_PIN_ENTRIES` | 2 487 wpisów zipa (wszystkie pliki) |
| `RUNTIME_PIN_FILES` | 2 475 plików manifestu runtime'u |
| `RUNTIME_PIN_UNPACKED` | 1 098 088 376 B po rozpakowaniu |
| `RUNTIME_PIN_TEMPLATE_ZIP` | `ps5pcgl-template-0.2.0-ps5steam.36.zip` (od 1.4.2) |
| `RUNTIME_PIN_TEMPLATE_ZIP_SIZE` | 136 936 308 B |
| `RUNTIME_PIN_TEMPLATE_ZIP_SHA256` | `6238a36beac3b11aaefb7cf3fb316200751a090869087f6a8204fd5b15ce57c2` |
| `RUNTIME_PIN_TEMPLATE_MANIFEST_SHA256` | `71b92061e345885a000f1d14743d02777b1cba089fd7a017fde09ddc12a2416b` (`template.json`, bajty jak w szablonie wgrywanym z Maca) |
| `RUNTIME_PIN_TEMPLATE_ENTRIES` / `RUNTIME_PIN_TEMPLATE_FILES` | 1 933 wpisy zipa / 1 932 pliki z `template.json` |
| `RUNTIME_PIN_TEMPLATE_UNPACKED` | 382 372 968 B po rozpakowaniu |

Adres pobierania budowany w kodzie (`runtime_fetch_url_path`):
`https://github.com/<owner>/<repo>/releases/download/runtime-<wersja>/<zip>` (`RELEASE_FETCH_OWNER` /
`RELEASE_FETCH_REPO` z `src/release_fetch.h`). `pw.bin` wydania `.36`: sha256
`9a62f403c701cf61b17e5470a85fd105ed1590546767f6c0ff159d7e8550d639` (z `release.json`).

Aplikacja 1.4.3 przypina `0.2.0-ps5pcgl.37` — pierwsze wydanie z publicznymi nazwami `ps5pcgl` (tag
`runtime-0.2.0-ps5pcgl.37`, zasoby `ps5pcgl-runtime-0.2.0-ps5pcgl.37.zip`, `ps5pcgl-template-0.2.0-ps5pcgl.37.zip`, manifest
`ps5pcgl-runtime.json`); wartości: [RUNTIME_37.md](RUNTIME_37.md) §9, nazwy: [REBRAND.md](REBRAND.md).

## 3. Układ folderów na konsoli

Korzeń runtime'u: `/data/ps5pcgamelauncher-runtime/` (rodzic `APP_PATH_RUNTIME_PRIVATE`).

| Ścieżka (pod korzeniem) | Rola |
| --- | --- |
| `pw-<wersja>/` | zainstalowany runtime (manifest `ps5pcgl-runtime.json` od `.37`, `ps5steam-runtime.json` do `.36` — `runtime_check` czyta oba, zadanie bierze nazwę z pinu `RUNTIME_PIN_MANIFEST`). Starsze wydania podlegają zasadom z §13 |
| `runtime/gbe/<tag>/` | gbe_fork z manifestem `gbe.json`; ponownie użyty tylko po pełnej kontroli |
| `runtime/template/<wersja>/` | szablon prefiksu Wine z `template.json` (`APP_PATH_TEMPLATE`, stąd kopiowany prefiks każdej gry) |
| `.download-template-<wersja>.zip(.part)` | pobieranie szablonu (jak zip runtime'u: wznawiane, usuwane po instalacji) |
| `.old-template-<wersja>/` | poprzedni szablon podczas podmiany; usuwany po jej zakończeniu |
| `.kept-template-<wersja>/` | szablon innej kompilacji (stan szablonu `OTHER`) zachowany przy zastąpieniu |
| `.download-<wersja>.zip.part` | pobieranie w toku; zostaje po przerwaniu albo anulowaniu i jest wznawiane (Range) |
| `.download-<wersja>.zip` | pobrany zip po kontroli sumy; usuwany po instalacji |
| `.staging-<wersja>-<token><n>/` | rozpakowanie jednego zadania (nowa nazwa dla każdego zadania); zawsze usuwany, stare przy następnym zadaniu |
| `.commit-<wersja>` | dziennik podmiany pary `pw` + `gbe` (`had_pw had_gbe new_gbe`); istnieje tylko w trakcie podmiany |
| `.old-pw-<wersja>/`, `.old-gbe-<tag>/` | poprzednia kopia podczas podmiany; usuwana po jej zakończeniu |
| `.kept-pw-<wersja>/` | `pw-<wersja>` innej kompilacji (stan `OTHER`, np. wgranie z Maca) zachowany przy zastąpieniu |
| `.install-lock` | blokada instalatora z tokenem procesu (jedno zadanie naraz) |

## 4. Zadanie i etapy

`runtime_fetch_run` działa na wątku roboczym; etapy (`RUNTIME_FETCH_STAGE_*`):

| Etap | Nazwa | Co robi |
| --- | --- | --- |
| 1 | CHECK | przypięcie = wersja uruchamiana; korzeń i blokada; odzysk przerwanej podmiany; kontrola stanu (szybka, przy naprawie pełna); `OK` → koniec |
| 2 | SPACE | wolne miejsce: brakująca część zipa + rozpakowanie, ponad rezerwę `/data` |
| 3 | DOWNLOAD | HTTPS z przekierowaniami GitHuba, wznawianie, kontrola rozmiaru i SHA-256 |
| 4 | EXTRACT | ponowna kontrola miejsca, rozpakowanie do `.staging-…` |
| 5 | VERIFY | liczba wpisów = przypięta; pełna kontrola `pw` i `gbe` wobec przypiętych manifestów; nic poza nimi |
| 6 | COMMIT | podmiana pary z dziennikiem; stara kompilacja do `.kept-pw-…` przy stanie `OTHER` |
| 7 | CLEANUP | usunięcie staging i zipa |
| 8 | DONE | gotowe |

Stan runtime'u (`runtime_fetch_status`): 0 `OK`, 1 `MISSING` (brak `pw-<wersja>`), 2 `CORRUPT` (brak pliku, inny rozmiar
albo suma, zepsuty gbe), 3 `OTHER` (manifest nie jest przypiętym — inna kompilacja). Tryb szybki: sumy manifestów, obecność
i rozmiar każdego pliku; pełny: także SHA-256 każdego pliku i brak plików spoza manifestów. Brakujące bity wykonywania
plików `exec` są naprawiane (`chmod 0755`).

Flagi zadania: `RUNTIME_FETCH_REPAIR` (najpierw pełna kontrola, pobranie tylko gdy nie przejdzie), `RUNTIME_FETCH_FORCE`
(pobranie i zastąpienie mimo dobrej kontroli).

### Kody błędów

| Kod | Nazwa | Znaczenie |
| --- | --- | --- |
| −1 | `RELEASE_FETCH_E_ARG` | zły argument albo adres spoza dozwolonych hostów |
| −2 | `RELEASE_FETCH_E_NET` | połączenie, TLS, odczyt, za wolny transfer (do wznowienia) |
| −3 | `RELEASE_FETCH_E_HTTP` | nieoczekiwany status HTTP (np. 404 przy prywatnym repozytorium) |
| −4 | `RELEASE_FETCH_E_REDIRECT` | za dużo przekierowań albo przekierowanie na niedozwolony host |
| −5 | `RELEASE_FETCH_E_SIZE` | rozmiar inny niż przypięty |
| −6 | `RELEASE_FETCH_E_DIGEST` | SHA-256 inna niż przypięta (plik częściowy usunięty) |
| −7 | `RELEASE_FETCH_E_IO` | operacja na plikach |
| −8 | `RELEASE_FETCH_E_SPACE` | za mało miejsca (rezerwa `/data` zachowana) |
| −9 | `RELEASE_FETCH_E_ZIP` | zip uszkodzony, nieobsługiwana metoda, zły CRC |
| −10 | `RELEASE_FETCH_E_PATH` | wpis wychodzi poza cel (ścieżka bezwzględna, `..`, dowiązanie) |
| −11 | `RELEASE_FETCH_E_LIMIT` | za dużo wpisów albo za duża suma rozmiarów |
| −12 | `RELEASE_FETCH_E_CANCELLED` | anulowane |
| −13 | `RELEASE_FETCH_E_MEMORY` | brak pamięci |
| −14 | `RELEASE_FETCH_E_JSON` | niepoprawny JSON |
| −20 | `RUNTIME_FETCH_E_MANIFEST` | rozpakowany manifest (albo `gbe.json`) nie jest przypiętym |
| −21 | `RUNTIME_FETCH_E_VERIFY` | rozpakowany plik inny niż w manifeście albo zip ma inne wpisy |
| −22 | `RUNTIME_FETCH_E_PIN` | przypięcie nie jest wersją uruchamianą przez aplikację |
| −23 | `RUNTIME_FETCH_E_ROOT` | brak korzenia runtime'u na `/data` albo to nie folder |
| −24 | `RUNTIME_FETCH_E_BUSY` | trwa inne zadanie instalacji |

## 5. Gwarancje integralności

- **Hosty:** dokładna lista (`github.com`, `api.github.com`, `objects.githubusercontent.com`,
  `release-assets.githubusercontent.com`, `codeload.github.com`); przekierowanie poza nią, na `http://` albo ponad 5
  przekierowań → `RELEASE_FETCH_E_REDIRECT`. Zawsze TLS (port 443, stos TLS aplikacji); zwykły HTTP istnieje tylko w buildzie
  testowym (`-DRELEASE_FETCH_TEST`).
- **Zip:** rozmiar i SHA-256 wobec przypięcia; po pobraniu suma liczona **ponownie z pliku na dysku** (jeden zwykły plik bez
  dodatkowych twardych dowiązań), dopiero potem `rename` z `.part`. Gotowy plik po awarii też jest sprawdzany od nowa, nigdy
  po nazwie.
- **Wznawianie:** `Range` od długości `.part`; 416 → raz od zera; 200 zamiast 206 → od zera; zła suma po wznowieniu → raz od
  zera (zachowane bajty mogły być śmieciami po utracie zasilania); `fsync` co 32 MiB. Martwe połączenie: nagłówki w 30 s,
  co najmniej 64 KiB na 60 s, inaczej `E_NET` z zachowaniem `.part`; do 3 ponowień w jednym zadaniu.
- **Rozpakowanie** (`release_fetch_unzip`): tylko `stored`/`deflate`, zip64; bez szyfrowania i archiwów dzielonych; nagłówek
  lokalny zgodny z katalogiem centralnym; CRC-32 każdego pliku; odmowa nazw bezwzględnych, `..`, `.`, `//`, `\`, `:`, znaków
  sterujących i dowiązań; limity liczby wpisów i sumy rozmiarów z przypięcia.
- **Pełny spis:** liczba wpisów = `RUNTIME_PIN_ENTRIES`, manifesty = przypięte sumy, każdy plik z manifestu o właściwym
  rozmiarze i SHA-256, liczba plików `pw` = `RUNTIME_PIN_FILES`, w staging nic poza `pw-<wersja>/` i `runtime/gbe/<tag>/`.
- **gbe:** zainstalowany folder gbe jest ponownie użyty tylko po pełnej kontroli (inne wersje runtime'u mogą dzielić tag);
  inaczej podmieniany razem z `pw` jako para.

## 6. Odzysk

- **Przerwana podmiana** (jest `.commit-<wersja>`): przy następnym zadaniu albo sprawdzeniu stanu (gdy żadne zadanie nie
  trwa) każdy folder pary wraca do stanu sprzed podmiany — z `.old-*` albo jest usuwany, jeśli wcześniej go nie było.
- **Bez dziennika:** `.old-*` obok istniejącego folderu to resztka zakończonej podmiany (usuwana); `.old-*` bez folderu to
  jedyna kopia (przywracana).
- **Staging** innych zadań (`.staging-*`) jest usuwany na początku zadania; nieudane zadanie zawsze usuwa swój staging.
- **Zip:** po anulowaniu albo braku miejsca zostaje do wznowienia; po nieudanym rozpakowaniu/kontroli jest usuwany (pasował do
  sumy, więc błąd był lokalny — następna próba pobiera od nowa).
- **Blokada:** `.install-lock` z tokenem innego uruchomienia procesu (aplikacja po awarii) jest przejmowana jako nieaktualna.
- **Stan `OTHER`:** zastępowany `pw-<wersja>` trafia do `.kept-pw-<wersja>` (poprzedni `.kept-pw-…` jest usuwany); stan
  `CORRUPT` jest po prostu zastępowany.

## 7. Miejsce

Potrzebne ponad rezerwę `APP_PATHS_CONSOLE_RESERVE` (60 GiB „wolnych” na `/data`) i margines 16 MiB: brakująca część zipa
(do 374 019 138 B) + 1 098 088 376 B rozpakowania — razem ok. 1,37 GiB (1 472 107 514 B) za sam runtime. Od 1.4.2 doliczany
jest szablon (136 936 308 B + 382 372 968 B): pierwsze pobranie obu części to ok. **1,85 GiB** (1 991 416 790 B), sam szablon
ok. **495 MiB** (519 309 276 B). Liczone są tylko części do pobrania.
Podmiana to `rename` (bez dodatkowego miejsca). Przed rozpakowaniem miejsce jest sprawdzane ponownie.

## 8. Diagnostyka

Zdarzenia `runtime.stage` / `runtime.failed`, kody 1000+ ([DIAGNOSTICS.md](DIAGNOSTICS.md), „Pobieranie runtime'u
i aktualizacja aplikacji”): 1001–1008 etap, 1010–1013 stan (`error` = liczba złych plików), `runtime.failed` 1001–1008 =
etap porażki z `error` = −kod; od 1.4.2 także 1020–1023 = stan samego szablonu (`error` = liczba złych plików szablonu). Bez
ścieżek, nazw plików i adresów URL.

## 9. Znane ograniczenia

- Foldery `0777`, pliki `0644`/`0755` — jak w sprawdzonym wgraniu z Maca; runtime działa w tym samym tytule, a inne homebrew
  na PS5 i tak ma te same uprawnienia (nie jest granicą zaufania).
- Jeden proces aplikacji naraz: blokada na dysku zakłada, że nie działają równocześnie dwie kopie aplikacji.
- Brak podpisu niezależnego od GitHuba: zaufanie = przypięta w buildzie SHA-256 (zip nie pochodzący z wydania nie przejdzie
  kontroli, ale nowy runtime wymaga nowego builda aplikacji).
- Pobieranie ma sens dopiero, gdy repozytorium jest publiczne (prywatne → 404, `E_HTTP`).

## 10. Publikacja nowego runtime'u

1. Pakiet in-title: `runtime_build.py package --in-title` (po zwykłym wydaniu runtime'u — skill `runtime-release`,
   [RUNTIME_BUILD.md](RUNTIME_BUILD.md)).
2. `python3 scripts/runtime_build.py publish` → `dist/release/runtime-<wersja>/` (zip bez `pw.bin`, zip szablonu
   `ps5pcgl-template-<wersja>.zip`, manifest `ps5pcgl-runtime.json` (do `.36` `ps5steam-runtime.json`), `SHA256SUMS`, `SOURCES.txt`, `release.json`, `pw.bin` dla zipa
   aplikacji) i przypięcie `src/runtime_pin_data.h`. Szablon bierze z `.toolchain/runtime/template-build/` (albo
   `--template`), sprawdzony wobec `SHA256SUMS` tego folderu i zamka.
3. Wydanie GitHuba z tagiem `runtime-<wersja>` i **6 zasobami**: zip, zip szablonu, `ps5pcgl-runtime.json`, `release.json`,
   `SHA256SUMS`, `SOURCES.txt` (`pw.bin` nie jest zasobem runtime'u). Sumy zasobów muszą się zgadzać z `release.json`.
4. Build aplikacji z nowym przypięciem (`PS5PCGL_PRIVATE_RUNTIME_VERSION` = nowa wersja) i `native_app.py release` (bierze
   `pw.bin` z `dist/release/runtime-<wersja>/`) → wydanie aplikacji ([APP_UPDATE.md](APP_UPDATE.md) §8). Aplikacja zawsze
   pobiera tylko runtime przypięty w swoim buildzie.

Stan `.36` (2026-12-13): wydanie `runtime-0.2.0-ps5steam.36` opublikowane z 5 zasobami — **bez szablonu** (zgłoszenie #1).
Hotfix 1.4.2: do tego samego wydania dochodzi zasób `ps5pcgl-template-0.2.0-ps5steam.36.zip` oraz nowe `SHA256SUMS`
i `release.json`; zip runtime'u i jego suma bez zmian (przypina je też 1.4.0).

## 11. Szablon prefiksu (1.4.2)

Zgłoszenie #1 (1.4.0 z ProsperoStore, FW 13.60, runtime `.36`): każda gra kończyła się na „Sprawdzanie gry i runtime'u —
błąd” z powodem „Brak szablonu środowiska Windows dla tej wersji runtime'u”, a ponowne pobranie runtime'u nie pomagało.
Przyczyna: uruchomienie gry kopiuje prefiks z `APP_PATH_TEMPLATE` = `<runtime>/runtime/template/<wersja>/`
(`src/game_launch.c`, etap 7), ale wydanie runtime'u zawierało tylko `pw-<wersja>/` i `runtime/gbe/<tag>/`, a
`runtime_fetch.c` nie instalował szablonu. Na konsoli autora działało, bo szablon wgrał `runtime_deploy.py` z Maca.

| Element | Zachowanie od 1.4.2 |
| --- | --- |
| Zasób | `ps5pcgl-template-<wersja>.zip`: wpisy `runtime/template/<wersja>/…` i `template.json` (bajty bez zmian), powtarzalny (`rm.write_zip`) |
| Przypięcie | nazwa, rozmiar, SHA-256 zipa, SHA-256 `template.json`, liczba wpisów i plików, rozmiar po rozpakowaniu |
| Stan | runtime jest niepełny bez szablonu: `state` = `CORRUPT`, gdy `pw` i gbe są dobre, a szablon nie (`template_state`: `MISSING` / `CORRUPT` / `OTHER`) |
| Kontrola zainstalowanego | szybka: suma `template.json`, obecność i rozmiar plików; pełna: + SHA-256 każdego pliku (pliki spoza listy nie są błędem) |
| Zadanie | pobiera tylko brakujące części: przy dobrym `pw-<wersja>` sam szablon (bez ponownego pobrania 357 MB i bez restartu aplikacji; powiadomienie „Runtime gotowy — możesz uruchomić grę”) |
| Instalacja | wznawiane pobieranie, SHA-256 wobec przypięcia, rozpakowanie do tego samego staging (reguły `release_fetch_unzip`), pełny spis (nic poza listą), `rename` na miejsce; foldery `0777` jak runtime |
| Rozmiar w UI | Ustawienia > Runtime i pytanie przy „Graj” pokazują to, co faktycznie trzeba pobrać (`runtime_fetch_needed`) |
| Gra bez szablonu | błąd „Pliki środowiska gier są niekompletne lub uszkodzone” z pozycją „Pobierz runtime”; zadanie pobiera szablon, po nim „Spróbuj ponownie” uruchamia grę |


## 12. Postęp na każdym ekranie (1.4.3)

Próba na czystej konsoli (1.4.3 test): pobieranie runtime'u i szablonu (≈487 MB) było widać tylko w Ustawienia > Runtime, a
pobieranie gier — u góry każdego ekranu. Nowy użytkownik, który nie zajrzy do Ustawień, uzna, że aplikacja stoi, i może ją
zamknąć albo odinstalować w trakcie. Od 1.4.3 zadanie runtime'u jest na górnym pasku każdego ekranu, obok pobierania gier.

| Miejsce | Zachowanie |
| --- | --- |
| Górny pasek (`top_bar`, `src/ui_screens.c`) | pierścień z postępem i wiersz `app_shell_runtime_line`: „Pobieranie runtime'u 40% · 195 MB / 487 MB”, „Pobieranie szablonu Windows …”, „Instalowanie runtime'u 24%”, „Sprawdzanie runtime'u 48%”, „Runtime: sprawdzanie 48%” (pełna kontrola naprawy), „Instalowanie runtime'u…” (podmiana), „Runtime: przygotowanie…”; po lewej od pobierania gier, przy braku miejsca krótsza forma („Runtime 40% · 195 MB / 487 MB”, potem „Runtime 40%”) |
| Koniec zadania | „Runtime gotowy” (zielony) albo „Pobieranie runtime'u nie powiodło się” przez `UI_RT_ENDED_MS` (10 s, `UiModel.system_rt_ended` z mostka); potrzebny restart: „Runtime: uruchom ponownie aplikację, by dokończyć” aż do restartu |
| Część zadania | `RuntimeFetchJob.part` (nowe wywołanie zwrotne) podaje, czy bajty etapów DOWNLOAD/EXTRACT należą do runtime'u (1), czy do szablonu (2); `UiSysUpdate.rt_part` |
| Wiersz „Graj” (szczegóły gry) | wartość: postęp zadania (każda gra na nie czeka) albo potrzebny restart; „Runtime gotowy” tylko dla gry, której „Graj” zadanie uruchomiło (`AppShell.runtime_for`) |
| Ekran uruchamiania po błędzie runtime'u | w trakcie: nagłówek „Gra czeka na runtime”, wiersz postępu z paskiem, „Przerwij pobieranie”; po nim: „Uruchom grę” (ponowna próba) albo „Uruchom ponownie teraz” (pytanie o restart); po błędzie: powód i „Pobierz runtime”; po anulowaniu: zwykły błąd |
| Pytanie „Zakończyć aplikację?” | w trakcie zadania dodatkowa linia: przed podmianą „Pobieranie runtime'u zostanie przerwane. Pobrane dane zostają…” (zamknięcie anuluje zadanie, `.download-*.zip.part` zostaje i następne pobranie wznawia je nagłówkiem `Range`; po pobraniu cały zip zostaje i jest sprawdzany ponownie); w podmianie: „aplikacja zamknie się po zakończeniu instalacji” (`system_update_stop` czeka). Wyjścia nie blokuje |
| Pytanie „Pobrać runtime?” | „Postęp: na górnym pasku.” zamiast „Postęp: Ustawienia > Runtime.” |

Teksty tylko z katalogu (`runtime.fetch.bar.*`, `runtime.fetch.launch.*`, `runtime.fetch.exit.*`, `runtime.fetch.item.play`);
wątek roboczy podaje tylko etap, część i bajty. Przycisk PS (zawieszenie aplikacji) jest poza kontrolą aplikacji — zadanie
działa dalej w tle tak jak pobieranie gier.

Testy hosta: `tests.test_app_shell` (scenariusz 96: wiersz na każdym etapie i części, krótkie formy, koniec, wiersz Graj,
ekran uruchamiania), `tests.test_ui_bridge` (`system_rt_ended` przez 10 s), `tests.test_system_update` (`rt_part`),
`tests.test_runtime_fetch` (kolejność części: runtime, szablon), `tests.test_ui_screens` (widoki `topbar-runtime-*`,
`launch-runtime-*`, `exit-runtime*` z pełnym stanem konsoli: Steam, Epic i GOG, z pobieraniem gry i bez).

Próby na PS5: (1) czysta konsola, „Graj” → „Pobierz” → postęp na górnym pasku na Start, w Bibliotece, w szczegółach, w
grupie Ustawień i w Pobieraniu, równolegle z pobieraniem gry; (2) ekran nieudanego uruchomienia → „Pobierz runtime” → postęp
na nim, potem „Uruchom grę” albo „Uruchom ponownie teraz”; (3) „Zakończ” w trakcie pobierania, ponowne uruchomienie i
„Pobierz runtime” — pobieranie rusza od miejsca przerwania (log: brak ponownego pobrania pobranej części).

### Po przeglądzie (1.4.3)

- **Koniec zadania osobno od stanu:** `UiSysUpdate.rt_end_seq`, `rt_end_state`, `rt_end_class`, `rt_end_error`,
  `rt_end_recover` — sprawdzenie stanu po zadaniu (np. opóźnione sprawdzenie przy starcie) nadpisuje `rt_state`, ale nie wynik
  zadania. Mostek odczytuje koniec po numerze sekwencji przed uruchomieniem czegokolwiek nowego, także gdy nigdy nie widział
  zadania w stanie RUNNING (szybki błąd); przyjęty start nowego zadania od razu zdejmuje z paska poprzedni wynik.
- **Błąd po podmianie:** zadanie, które nie powiodło się po punkcie zatwierdzenia, nie jest pokazywane jako „zainstalowany”:
  pasek „Runtime: instalacja nieudana (powód) — uruchom ponownie aplikację”, ekran uruchamiania „Instalacja runtime'u nie
  powiodła się” z powodem i informacją, że restart przywróci poprzedni stan, przycisk „Uruchom ponownie teraz”. Błąd przed
  podmianą pokazuje powód („Pobieranie runtime'u nie powiodło się: brak połączenia”).
- **Zakończ:** przyjęcie „Zakończ” od razu przerywa zadanie przed podmianą (`system_update_exit`, pod blokadą punktu
  zatwierdzenia, przed zamykaniem mostka i innych wątków; diagnostyka 1127). Gdy podmiana już trwa, pytanie mówi, że aplikacja
  zamknie się po instalacji (`can_cancel`). Zdanie o samoczynnym wznowieniu tylko przy pobieraniu gier; runtime rusza od
  miejsca przerwania, gdy gracz znów wybierze „Pobierz runtime”.
- **Jeden budżet szerokości nagłówka:** konta, pobieranie gry, wiersz runtime'u, ostrzeżenie o kontrolerze i pigułka wyszukiwania
  Biblioteki dzielą jeden wiersz: wiersz runtime'u najpierw przechodzi na krótkie formy, ostrzeżenie jest skracane, a pigułka
  wyszukiwania przechodzi do wiersza kart (za R1), gdy w nagłówku nie ma dla niej miejsca.
- **Prawdziwa ścieżka:** `tests.test_runtime_progress` — prawdziwy `UiBridge` z prawdziwym `system_update.c` (atrapa
  `runtime_fetch_run`), `app_shell` i ekrany UI 2.0 rysowane z `ui_bridge_model()` jak w pętli klatek konsoli: tekst na górnym
  pasku Start, Biblioteki, Ustawień i szczegółów gry oraz wartość wiersza „Graj” w trakcie zadania.

## 13. Automatyczne pobieranie i usuwanie starszych wydań (1.4.8)

Przy każdym starcie, także po aktualizacji aplikacji, gotowa lub pusta biblioteka może uruchomić jedno zadanie w tle.
Kontrola przed uruchomieniem gry musi wskazywać `MISSING` lub `OUTDATED`, a kontrola przypięcia `MISSING` lub `CORRUPT`.
Aplikacja czeka na wolny wątek zadań systemowych, ekran, na którym można otworzyć okno, i potwierdzenie połączenia.
Wystarczy Steam online (`m->online`) albo aktywna sesja Epic lub GOG potwierdzona po zalogowaniu, odświeżeniu sesji
lub udanej synchronizacji biblioteki w tym uruchomieniu. Sam zapisany stan logowania, ponowne łączenie ani
nieudana synchronizacja nie wystarczą.

Przy samych grach lokalnych bez kont aplikacja korzysta z wyniku sprawdzenia aktualizacji na GitHubie
w tym uruchomieniu (`UI_UPD_CURRENT` lub `UI_UPD_AVAILABLE`). Nie wysyła dodatkowego zapytania. Do czasu udanego
sprawdzenia dostępne jest pobieranie ręczne. Późniejszy sukces nadal pozwala na jedną automatyczną próbę.

Automatyczne pobieranie nie ruszy bez `/data`, przy oczekującym restarcie,
podczas uruchamiania gry ani dla innej kompilacji (`OTHER`, także inny szablon). Można nadal wybrać naprawę ręcznie.

Kontrola przy starcie uwzględnia brakujące bajty zipów, rozmiary po rozpakowaniu, rezerwę 60 GiB i margines 16 MiB (§7).
Brak miejsca powoduje jedno ostrzeżenie. Wątek roboczy ponownie sprawdza miejsce przed pobraniem i rozpakowaniem. Pobiera
tylko potrzebne części. Po rozpoczęciu pobierania **OK** zamyka okno informacji, a **Anuluj pobieranie** przerywa zadanie
przed podmianą. Postęp widać w Pobieraniu i w Ustawienia → Runtime. Można nadal przeglądać bibliotekę i pobierać gry.
Anulowanie, odmowa startu lub błąd kończą automatyczne próby w tej sesji. Komunikat o błędzie pojawia się raz.
Pasek w bibliotece otwiera Runtime przyciskiem **L3**, a grupa w Ustawieniach ma oznaczenie. Ponowna próba wymaga
wyboru w tej grupie albo przy „Graj”. Po instalacji obowiązują zwykłe zasady restartu (§11).

Po weryfikacji pobranych części w katalogu roboczym i kontroli zainstalowanego runtime'u, GBE i szablonu instalator
pod blokadą `.install-lock` może odzyskać około 1,5 GB na wydanie. Usuwa tylko `pw-<wersja>` i `runtime/template/<wersja>`
dla `0.2.0-ps5pcgl.N`, gdzie 37 ≤ N ≤ 999999, bez zer wiodących. Cała rodzina `0.2.0-ps5steam.N` pozostaje na dysku,
w tym szablony .32 i .33 oraz runtime .36. Sprzątanie pomija `runtime/gbe`.

- Pozostają przypięta wersja, nowsze zainstalowane wydania i najnowsza zainstalowana wersja poniżej przypiętej wraz
  z szablonem do wycofania aktualizacji offline. Dla .41 jest to .40, a przy braku .40 może to być .39. Decyduje
  najwyższy wcześniejszy numer katalogu `pw-*`. Zostaje też nowszy szablon bez pakietu. Jeśli pozostały tylko
  szablony, zachowujemy najnowszy wcześniejszy.
- Osobny runtime `PPSA99995` i jego szablon są chronione także przy aktywnym prywatnym runtime. Sprawdzamy obie
  nazwy manifestów. Jeśli nie można bezpiecznie ustalić wersji zainstalowanego tytułu, sprzątanie czeka.
- Obecność `.commit-<wersja>`, `.old-pw-<wersja>`, `.old-template-<wersja>`, `.kept-pw-<wersja>` lub
  `.kept-template-<wersja>` chroni obie części starszego wydania. Staging jest sprzątany osobno na początku zadania (§6).

Zatwierdzenie podmiany usuwa dziennik (§6). Instalator najpierw zmienia nazwy wybranych katalogów w miejscu na
`.trash-pw-<wersja>` lub `.trash-template-<wersja>`. Opóźnione zadanie startowe powtarza sprzątanie po pomyślnej
szybkiej kontroli bez trwającej podmiany. Obsługuje przerwanie przed zmianą nazw i po niej. Po wycofaniu aktualizacji
usuwa też niechronione pozostałości z numerem powyżej przypięcia. Kontrola przed pierwszą klatką nie sprząta wersji.
Kontrola stanu rozpoznaje dowiązania do wspólnych katalogów z wdrożeń z Maca. Odzysk, instalacja i sprzątanie pomijają
takie układy. Natywne przejście przez `app_dir` sprawdza katalogi przez `lstat` i usuwa same dowiązania wewnętrzne.
Niepełny odczyt odracza sprzątanie. Limity na katalog nadrzędny to 1024 wpisy i 128 kandydatów. Usuwanie ma limit
1000 przebiegów na katalog, wspólny budżet 65 536 wpisów i głębokość 32.
Pozostałości nie unieważniają instalacji. Diagnostyka podaje liczbę usuniętych katalogów
(1030), logiczny rozmiar zwykłych plików po usunięciu ostatniego dowiązania (1031 starsze i 1032 młodsze 32 bity
bez znaku) oraz liczbę błędów sprzątania (1033). Faktycznie zwolnione miejsce może się różnić. Na PS5 sprawdzić anulowanie,
ręczne ponowienie, postęp obok pobieranej gry, restart i dokończenie przerwanego usuwania.
