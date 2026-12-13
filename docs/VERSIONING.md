# Numer wersji aplikacji

[English version](en/VERSIONING.md)

Od 2026-11-02 aplikacja ma **numer wersji** obok identyfikatora buildu. Pierwsza numerowana wersja: **1.0.0**.

## 1. Wersja a build

| | Wersja | Build |
| --- | --- | --- |
| Postać | `MAJOR.MINOR.PATCH` (np. `1.0.0`) | 12 znaków hex (np. `a44672558143`) |
| Źródło | plik `VERSION` w katalogu głównym — zmieniany ręcznie przy wydaniu | skrót SHA-256 źródeł, konfiguracji diagnostyki, wariantu i wersji (`scripts/ps5.py`) |
| Znaczenie | dla ludzi: co się zmieniło między wydaniami | dla narzędzi: dokładnie który plik binarny |

- **MAJOR** — zmiany niezgodne (np. format danych bez migracji, inne wymagania konsoli).
- **MINOR** — nowe funkcje (np. dźwięki interfejsu, nowa platforma).
- **PATCH** — poprawki bez nowych funkcji.
- Ograniczenia formatu PS5: MAJOR ≤ 99, MINOR i PATCH ≤ 999 (`contentVersion`), a dla pakietu `.pkg` MINOR ≤ 99 (§2).
  `scripts/ps5.py app_version()` odrzuca inny zapis (bez `v`, bez przyrostków, bez zer wiodących).
- Ten sam kod z inną wersją ma inny build (wersja wchodzi do skrótu).

## 2. Gdzie widać wersję

- **Aplikacja:** Ustawienia → ostatni wiersz „Wersja aplikacji” (EN „App version”): `1.0.0 (build a44672558143)`; tylko
  informacja (✕ i ←/→ nic nie robią). Stopka ekranów nadal pokazuje sam build.
- **`build_info.h`:** `PS5PCGL_VERSION` obok `PS5PCGL_BUILD_ID`; w kodzie przez `src/app_version.h` (testy hosta bez buildu:
  `0.0.0-dev`, build `host`).
- **`sce_sys/param.json`:** `contentVersion` = `MM.mmm.ppp` (1.0.0 → `01.000.000`; wcześniej stałe `01.000.003`),
  `masterVersion` bez zmian (`01.00`). `native_app.py build` zapisuje go z szablonu `packaging/sce_sys/param.json`.
- **`dist/build-info.json`, `dist/native-build-info.json`:** pola `version` i `content_version`.
- **Pakiet `.pkg`:** nazwa `PS5-PC-Game-Launcher-<wersja>.pkg`, wersja pakietu `MAJOR.MINOR` (`01.00`), `pkg-build-info.json`
  ([PACKAGING.md](PACKAGING.md)).
- **Dziennik `PROGRESS.md`:** przy wdrożeniu podajemy wersję i build (np. „1.0.0 / `a44672558143`”).

Powiadomienie startowe aplikacji (od 1.2.20) pokazuje „PS5 PC Game Launcher v<wersja>” i, gdy wybrany jest prywatny runtime,
drugą linię „Runtime <wersja runtime'u>”. Stały znacznik „PS5 PC Game Launcher: ELF dziala! Build …” zostaje tylko w pliku ELF
(narzędzia i testy go tam szukają) oraz w powiadomieniach payloadów konsoli (instalator, aktualizator, naprawa).

## 3. Wydanie nowej wersji

1. Zmień `VERSION` (np. `1.1.0`).
2. Wpis w `PROGRESS.md` i `PROGRESS.en.md` (wersja, build, co nowego).
3. `python3 scripts/native_app.py release` — archiwum `dist/release/PPSA99587-X.Y.Z.zip` do wydania na GitHubie (pakiet
   `.pkg` nie startuje, [PACKAGING.md](PACKAGING.md)); dla własnej konsoli `update` jak dotąd.

## 4. Kanały wydań na GitHubie

Decyzja użytkownika z 2026-12-13 (od 1.3.0). Aplikacja wybiera aktualizację według [APP_UPDATE.md](APP_UPDATE.md): kanał
stabilny widzi tylko wydania zwykłe, kanał testowy (Ustawienia → Aktualizacja aplikacji → Kanał testowy) także wydania
wstępne; zawsze wygrywa najwyższa wersja wyższa od zainstalowanej.

| Kanał | Wydanie GitHub | Numer | Przykład |
| --- | --- | --- | --- |
| Testowy (codzienne aktualizacje) | prerelease, nie „Latest” | PATCH + 1 | 1.3.1, 1.3.2, 1.3.3 … |
| Stabilny | zwykłe wydanie, „Latest” | MINOR + 1, PATCH = 0 | 1.4.0, potem 1.5.0 |

- Po wydaniu stabilnym `X.Y.0` kolejne wydania wstępne to `X.Y.1`, `X.Y.2` … aż do następnego stabilnego `X.(Y+1).0`.
- Konsola z kanałem testowym dostaje też każde wydanie stabilne (jest wyższe od ostatniego wstępnego).
- Tag `vX.Y.Z`, zasób `PPSA99587-X.Y.Z.zip`, nigdy `latest` w nazwie; każde wydanie ma nowy tag i nowy plik
  ([RELEASE.md](RELEASE.md)).
- Publikacja wydania wstępnego: `gh release edit vX.Y.Z --draft=false --prerelease --latest=false`; stabilnego:
  `gh release edit vX.Y.0 --draft=false --latest`.
