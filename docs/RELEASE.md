# Wydanie publiczne

[English version](en/RELEASE.md)

Repozytorium publiczne na GitHubie i katalogi homebrew (recompstore.com, prosperostore.net). Ten dokument opisuje,
co trafia do repozytorium, jak pilnujemy, żeby nie wyciekły dane prywatne, i co trzeba zrobić przed wydaniem.

## Co jest publiczne

| Publiczne | Tylko lokalnie (`.gitignore`) |
| --- | --- |
| `src/`, `console/`, `pe_helpers/`, `packaging/`, `scripts/`, `tests/`, `contract/`, `lang/`, `assets/`, `docker/`, `service/` | `.toolchain/`, `.local/`, `build/`, `dist/`, `logs/`, `.cache/` |
| `third_party/` (fork prospero-win jako seria łatek, zamki, licencje) | `config/network.json`, `config/server-ca.pem` (konfiguracja sieci tego komputera) |
| `README.md` (EN, domyślny na GitHubie), `README.pl.md`, `THIRD_PARTY.md`, `LICENSE` | `CLAUDE.md`, `.claude/`, `PROGRESS*`, `PLAN*` |
| Dokumentacja techniczna `docs/X.md` + `docs/en/X.md` | `docs/research/`, `NIGHT_PLAN_*`, `MORNING_*`, `BACKLOG*`, `PLAN_*`, `IMPLEMENTATION_LOG*`, `*_VERIFICATION.md` |

Odnośniki z dokumentacji publicznej do plików lokalnych zamieniono na zwykły tekst.

## Dane lokalne

- `.local/console.env` — adresy dla skryptów (`PS5_HOST=…`, `LOG_HOST=…`); czyta je `scripts/local_env.py`,
  zmienne środowiska mają pierwszeństwo.
- `.local/leak_terms.txt` — prywatne słowa, których nie może być w publikowanych plikach (po jednym w linii, bez
  rozróżniania wielkości liter). Używa ich skaner i testy (`tests/leak_terms.py`); sama lista nigdy nie jest publikowana.
- `config/network.json` i `config/server-ca.pem` — tworzy je `python3 scripts/service.py setup --host … --ps5 …`;
  bez nich build kończy się czytelnym błędem.

## Skaner przecieków

`python3 scripts/leak_scan.py` sprawdza pliki, które git by opublikował: prywatne adresy IPv4, ścieżki domowe,
adresy MAC, słowa z `.local/leak_terms.txt`, pliki z prywatnych ścieżek i pliki ponad 8 MiB. Haki `.githooks/pre-commit`
(`--staged`) i `.githooks/pre-push` (`--pushed`) włącza `git config core.hooksPath .githooks`. W dokumentacji zamiast
adresów piszemy `$PS5_HOST` i `$LOG_HOST`.

## Wymagania sklepów

| Sklep | Wymagania |
| --- | --- |
| prosperostore.net | Natywny tytuł (`eboot.bin`, `sce_sys/param.json`), `.zip` z folderem `<TITLEID>/` na górze, z opublikowanego wydania GitHub w publicznym repozytorium; nowy tag i nowy plik dla każdej wersji (bez `latest`); `contentVersion` rośnie; własny Title ID (nie cudzy); ikona kwadratowa 512×512 (min. 256), do 2 MiB; licencja pozwalająca na rozpowszechnianie; zgłoszenie przez PR `apps/<TITLEID>.json` z konta właściciela repozytorium |
| recompstore.com | Link do repozytorium GitHub, opis i obrazy; bez plików gier |

**ProsperoStore** (katalog `darkxex/ps5-homebrew-catalog`), od 1.4.0:

- `contentVersion` narzędzia katalogu czytają z `sce_sys/param.json` repozytorium przy tagu wydania (wolą ten obok
  `sce_sys/icon0.png`, gdy `icon_url` to adres raw.githubusercontent.com kończący się na `/sce_sys/icon0.png`). Dlatego
  repozytorium ma `packaging/sce_sys/param.json` z prawdziwym `contentVersion` wersji z `VERSION` i obok niego ikonę
  `packaging/sce_sys/icon0.png` (512×512 PNG, bajty z `render_icon` w `scripts/native_app.py`); `tests.test_update` pilnuje
  obu, a `native_app.py release` zatrzymuje się, gdy się rozjadą.
- Bot katalogu proponuje przejście na najnowsze wydanie, **także wstępne**, szukając zasobu o nazwie z katalogu ze zmienioną
  wersją (`PPSA99587-1.3.0.zip` → `PPSA99587-<nowa>.zip`). Wydania wstępne mają więc zasób `PPSA99587-X.Y.Z-test.zip`
  (`native_app.py release --prerelease`), stabilne `PPSA99587-X.Y.Z.zip` ([VERSIONING.md](VERSIONING.md) §4).

## Przed pierwszym wydaniem

1. ~~Build wydania bez adresów tego komputera~~ — `python3 scripts/native_app.py release`: bez `--log-host`, konfiguracja
   sieci `127.0.0.1` i bez lokalnego CA (`network_deps.RELEASE_NETWORK`), wynik `dist/release/PPSA99587-<wersja>.zip`
   z folderem `PPSA99587/` na górze i plik `.sha256`.
2. ~~`contentId` bez prefiksu `UP9000`~~ — od 1.2.13 `XX0000-PPSA99587_00-PS5PCGL000000001`.
3. ~~Runtime pobierany przez aplikację, z własnym Title ID zamiast `PPSA99995` z upstreamu~~ — zbudowane (1.3.0), pobieranie
   runtime'u i samoaktualizacja potwierdzone na konsoli 2026-12-13: runtime w tytule `PPSA99587` (`pw.bin` w zipie aplikacji), pobieranie z wydania
   `runtime-0.2.0-ps5steam.36` ([RUNTIME_FETCH.md](RUNTIME_FETCH.md)), samoaktualizacja aplikacji ([APP_UPDATE.md](APP_UPDATE.md)).
   Od 2026-12-13 repozytorium jest publiczne; opublikowane wydania `v1.3.0` (Latest) i `runtime-0.2.0-ps5steam.36`,
   `v1.3.1` jako prerelease.
4. ~~Runtime `.33`: przypięcie forka po zmianie wektorów testowych łatki 0084~~ — zrobione w `0.2.0-ps5steam.33`
   ([RUNTIME_33.md](RUNTIME_33.md)).
5. ~~`python3 scripts/leak_scan.py` bez znalezisk, `make test` zielony, sprawdzenie klona z samymi plikami śledzonymi~~ —
   zrobione 2026-12-13: pełne `make test` na drzewie 1.4.1 (`af4b7b6`) 2602 testy OK (13 pominiętych).
   Stan 2026-12-13 (drzewo 1.3.1): skaner 0 znalezisk; `make test` na drzewie 1.3.0 — 2594 testy, 12 niepowodzeń, wszystkie
   istniejące wcześniej: 11 z runtime'u `.36` bez przypięcia (pusty `eboot_build_id`), a dwunasty,
   `test_runtime23.Runtime23Children.test_project_scripts`, oczekuje przestarzałego, wpisanego na sztywno polecenia
   kopiowania `pw_child.elf` z `dist/PPSA99995` (skrypt budowy kopiuje dziś z `$dist`) — ten nie przejdzie także po pin;
   Poprawione 2026-12-13: `.36` przypięty ([RUNTIME_36.md](RUNTIME_36.md)) i test dopasowany do skryptu — `test_runtime*` 662 OK. Klon z samymi plikami śledzonymi:
   `93b17d6` (osobne drzewo robocze: skaner 0, testy tego etapu 62/62) oraz czysty klon `a8b3959` (bez `.local/`) — kroki CI
   przeszły: `modules_map.py --check`, `docs_parity.py` (120 par, 0 rozbieżności), `i18n.py check` 100/100, `leak_scan.py`
   na 1382 plikach — 0 znalezisk.
6. Ikona 512×512, opis jednym zdaniem, notatki wydania, tag `vX.Y.Z` i `.zip` `PPSA99587-X.Y.Z.zip`.
   Stan 2026-12-13: tag, zip i notatki opublikowane (`v1.3.0` Latest, `v1.3.1` prerelease, `runtime-0.2.0-ps5steam.36`); `sce_sys/icon0.png` w zipie 1.3.0 to PNG 512×512, 12 893 B; opis repozytorium na GitHubie ustawiony
   (jedno zdanie: „Homebrew for a jailbroken PS5 that runs Windows PC games you own from Steam, Epic Games, GOG and local
   folders.”).

## Wydanie runtime'u — lista kontrolna (od 1.4.2)

Zgłoszenie #1: wydanie `runtime-0.2.0-ps5steam.36` nie miało szablonu prefiksu Wine, więc u użytkowników bez wgrania
z Maca żadna gra nie startowała, a na konsoli autora (szablon wgrany przez `runtime_deploy.py`) wszystko działało. Przed
publikacją wydania runtime'u albo aplikacji z nowym przypięciem:

1. `python3 scripts/runtime_build.py publish` — folder wydania ma **6 zasobów**: zip runtime'u, zip szablonu
   `ps5pcgl-template-<wersja>.zip`, `ps5pcgl-runtime.json` (do `.36` `ps5steam-runtime.json`), `release.json`, `SHA256SUMS`, `SOURCES.txt`; `release.json`
   i `src/runtime_pin_data.h` mają pola `template_*` ([RUNTIME_FETCH.md](RUNTIME_FETCH.md) §11).
2. Sumy zasobów w `SHA256SUMS` = `release.json` = przypięcie aplikacji; po ponownym `publish` zip runtime'u już
   opublikowanego wydania musi mieć tę samą sumę (aplikacje wydane wcześniej go przypinają).
3. **Sprawdzenie od zera** (bez plików wgranych z komputera): `tests.test_runtime_fetch`
   (`test_from_scratch_runtime_and_template_then_the_launch_finds_the_template` — pusty folder danych, pobranie runtime'u
   i szablonu z lokalnego wydania, kontrola stanu, przygotowanie prefiksu z szablonu jak przy starcie gry) oraz na konsoli:
   folder szablonu odsunięty (albo konsola bez wgrania z Maca) → „Graj” → pobranie → gra startuje.
4. Po publikacji: lista zasobów wydania na GitHubie zgodna z punktem 1 (`gh release view runtime-<wersja>`).
5. **Obowiązkowo przed publikacją wydania aplikacji** (od 1.4.3, przegląd runtime'u `.37`): oba przypięte zasoby pobrane
   z ich adresów na GitHubie i porównane z `src/runtime_pin_data.h` — `python3 scripts/release_check_runtime_assets.py`
   (HTTPS, bez tokenu; rozmiar i SHA-256 zipu runtime'u i zipu szablonu). Kod wyjścia 1 = wydanie runtime'u niewysłane albo
   inne niż przypięcie: aplikacji nie publikować (pakiet aplikacji i testy hosta tego nie wykryją — biorą pliki lokalne).
   **Automatycznie** (przegląd 2 `.37`): `scripts/native_app.py release` (stabilne i `--prerelease`) uruchamia ten skrypt
   przed budowaniem i bez kodu 0 nie tworzy zipu wydania. `--skip-runtime-asset-check` pomija to sprawdzenie — tylko do
   testów, nigdy dla publikowanego wydania.
6. **Nazwy** (od `.37`, decyzja 2026-12-14): wersja `0.2.0-ps5pcgl.N`, tag `runtime-0.2.0-ps5pcgl.N`, zasoby
   `ps5pcgl-runtime-<wersja>.zip`, `ps5pcgl-template-<wersja>.zip`, `ps5pcgl-runtime.json`. Opublikowane wydania
   `runtime-0.2.0-ps5steam.N` (do `.36`) zostają bez zmian — nie zmieniać nazw ani zasobów już opublikowanych
   ([REBRAND.md](REBRAND.md), [RUNTIME_37.md](RUNTIME_37.md) §11).
