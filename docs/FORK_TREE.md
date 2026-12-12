# Drzewo git forka prospero-win (`scripts/fork.py`)

[English version](en/FORK_TREE.md)

Stan 2026-11-16. Fork prospero-win istnieje w repozytorium jako seria `third_party/prospero-win/patches/NNNN-*.patch`
(`git am` na przypiętej rewizji v0.2.0 `644e32e400c555e340d507383398c5d21b39b0b0`, pola `repository`/`revision`
w `third_party/prospero-win/UPSTREAM.json`). `scripts/fork.py` trzyma z tej serii trwałe drzewo git w `.local/fork`
(ignorowane): zmiana forka to zwykły commit, a pliki łatek są jego eksportem. Tylko git hosta — bez Dockera.

## 1. Polecenia

```sh
python3 scripts/fork.py checkout            # pobranie rewizji (płytko, tylko ten commit) + git am serii na gałęzi "series"
python3 scripts/fork.py status              # co się zmieniło w drzewie względem patches/ i patches/ względem blokady
python3 scripts/fork.py check [--wine]      # 1:1 commit ↔ plik, każda łatka się nakłada; --wine: także po upstream-patches/
python3 scripts/fork.py export [--from REV] [--rewrite]   # commity po ostatnim otagowanym → patches/
```

- **checkout** — `git init` (jeśli trzeba), `git fetch --depth 1 <repository> <revision>`, gałąź `series` na rewizji,
  potem każda łatka po kolei `git am -q --committer-date-is-author-date` z tożsamością budowania
  (`GIT_COMMITTER_NAME=sysophelper`, `GIT_COMMITTER_EMAIL=sysophelper@gmail.com`) — dokładnie jak
  `docker/runtime/build-title.sh`. Tagi: `fork-pin` (rewizja), `fork-base` (podstawa serii), `fork-NNNN` (commit każdej
  łatki, numer z nazwy pliku). Ponowne uruchomienie odtwarza gałąź z plików (te same łatki → te same id commitów);
  odmawia, gdy na `series` są nieeksportowane commity albo niezatwierdzone zmiany (`--force` je porzuca).
- **export** — `git format-patch` commitów po ostatnim otagowanym `fork-NNNN` (albo po `--from REV`). Commit na
  istniejącej pozycji, który zmienia to samo co plik i ma tę samą wiadomość/autora/datę, zostaje nietknięty
  (`--rewrite` wymusza ponowne wygenerowanie). Zmieniony commit nadpisuje plik **pod tą samą nazwą** (kompilacja nakłada
  łatki w kolejności nazw), z kopertą pliku: `From 000…` (`--zero-commit`), przedrostek tematu (`[PATCH 7/8]` przez
  `--subject-prefix`), podpis (`-- 2.43.0`, `-- 2.55.0` albo brak: `--signature=`/`--no-signature`). Nowy commit dostaje
  kolejny numer (maksimum + 1; luka 0009 zostaje) i nazwę od `git format-patch`. Blokady `UPSTREAM.json` export nie zmienia
  (`fork.patches`: plik, sha256, `origin` — przy wydaniu runtime).
- **check** — liczba commitów = liczba plików, tagi na miejscach, każdy commit zmienia to samo co jego plik (porównanie
  linii `-`/`+` i nagłówków plików, bez kontekstu, numerów hunków i linii `index`), a seria nakłada się po kolei w
  roboczym worktree na `fork-base` i daje te same commity. Commit zmieniony ręcznie (`commit --amend`, `cherry-pick`,
  `rebase`) ma inną datę commitera — to tylko uwaga („run checkout”), po `checkout` id są jak w budowaniu.
  `--wine` dodatkowo nakłada `upstream-patches/` i serię na `fork-pin` (kolejność `build-wine-ps5.sh`). Kod wyjścia 1 przy problemach.
- **status** — pozycje `new` (nieeksportowany commit), `changed` (inne zmiany niż plik), `message` (te same zmiany, inna
  wiadomość/autor/data), `missing`, niezatwierdzone pliki (`worktree`) i `unlocked` (plik ≠ sha256 w `UPSTREAM.json`).

Konfiguracja git użytkownika jest wyłączona (`GIT_CONFIG_GLOBAL=/dev/null`, `GIT_CONFIG_NOSYSTEM=1`): `format.*`, `diff.*`,
`am.*` czy podpisywanie commitów nie zmieniają wyniku. W drzewie ustawione jest lokalnie `user.name/email` = sysophelper.

## 2. Typowa praca

```sh
python3 scripts/fork.py checkout
cd .local/fork && $EDITOR native/pw_wine_display.c && git commit -am "ps5steam: …"   # nowa łatka
python3 scripts/fork.py export                 # → patches/0074-ps5steam-….patch, tag fork-0074
python3 scripts/fork.py check --wine           # także w kolejności budowania Wine
python3 scripts/fork.py checkout               # id commitów jak w budowaniu (tip = przyszły fork.eboot_build_id)
python3 scripts/fork.py status                 # „unlocked 0074…” — dopisać do UPSTREAM.json przy wydaniu
```

Poprawka istniejącej łatki: `git rebase -i fork-base` w `.local/fork` (edit), potem `export --from fork-NNNN^`
(np. `--from fork-0044` dla 0045) — zmieniony plik zostaje nadpisany pod swoją nazwą, niezmienione zostają.

## 3. Kontekst tytułu a kontekst Wine

- Budowanie **tytułu** (`build-title.sh`) nakłada na rewizję tylko serię forka; drzewo `fork.py` odwzorowuje ten
  kontekst. Wynik na prawdziwej serii (2026-11-16): `checkout` 72 łatek, tip `e6e31c38c0fb53e19b91f4b1fc3b01f2d7340074` =
  `fork.eboot_build_id` w `UPSTREAM.json` (runtime `0.2.0-ps5steam.22`); `check` i `check --wine` bez problemów.
- Budowanie **modułów Wine** (`build-wine-ps5.sh`) nakłada najpierw `third_party/prospero-win/upstream-patches/` (4 łatki
  upstreamu: #688 i in.; zmieniają m.in. `Makefile`, `tests/test_build_wine_ps5.py`, `wine/ps5/pw_wine_heap.c`), potem
  serię. `checkout --wine --dir .local/fork-wine` buduje takie drzewo (`fork-base` = szczyt upstream-patches; tip
  `3065f135a977…` — to hash `From` w 0073: seria była pisana w tym drzewie). Łatka, której kontekst zależy od
  upstream-patches (np. 0062 — hunki w `Makefile` i `tests/test_build_wine_ps5.py`, pisana z kontekstem 2 linii w drzewie
  Wine), musi nakładać się w obu kontekstach: zawsze `check --wine` po zmianie.

## 4. Odtwarzalność bajt w bajt

`export` bez `--rewrite` nie dotyka niezmienionych łatek, więc eksport niezmienionej serii daje identyczne pliki (test
`test_export_round_trip_is_byte_for_byte` i próba na prawdziwej serii: `export --from fork-base` → 0 zmian).
Wymuszone ponowne wygenerowanie (`--rewrite`) z zachowaniem koperty (opcje: `--no-numbered --subject-prefix=…
--abbrev=7`, `--zero-commit`, `--signature=…`/`--no-signature`, zapisany hash `From`) odtwarza bajt w bajt:

| Kontekst | Identyczne | Różnice |
|---|---|---|
| tytuł (`checkout`) | 36/72 | linie `index` i pozycje hunków drzewa Wine |
| Wine (`checkout --wine`) | 50/72 | 0001, 0003–0006, 0008, 0012–0014, 0016–0020, 0054–0060, 0062 |
| żaden | — | **0004, 0006, 0008, 0014, 0016, 0062** |

Nieodtwarzalne w żadnym kontekście: 0004, 0008, 0014, 0016 — pisane na drzewie pośrednim innej kolejności (linie `index`
i numery hunków nie pasują do żadnego prefiksu serii); 0006 i 0062 — zmniejszony kontekst (hunki `-U2`/edycja ręczna).
Linie `index` wyrażają bloby drzewa, w którym łatkę napisano, więc dla `git am` (bez `-3`) nie mają znaczenia — dlatego
`check` porównuje zmienione linie, a nie tekst, a `export` przepisuje tylko zmienione łatki.

## 5. Testy

`tests/test_fork_tool.py`: sztuczny upstream w katalogu tymczasowym (bez sieci) — checkout (tożsamość, daty, tagi,
idempotencja), round trip eksportu bajt w bajt (także `--rewrite` z kopertami zero/`[PATCH 7/8]`/bez podpisu/obcy hash i
nazwą nadaną ręcznie), nowy i zmieniony commit, ochrona pracy, łatka, która się nie nakłada, porównanie bez kontekstu,
`check --wine`, CLI. `RealForkTreeTest` — tylko gdy istnieje `.local/fork`: `check` bez problemów, `fork-pin` = rewizja,
a czyste drzewo w kontekście tytułu = `fork.eboot_build_id`.

```sh
.toolchain/contract-python/bin/python -m unittest tests.test_fork_tool -v
```
