# Nawigacja po kodzie (clangd / LSP)

English version: [en/CODE_NAVIGATION.md](en/CODE_NAVIGATION.md).

Kod C (`src/`, `console/`, `tests/*.c`) ma bazę poleceń kompilacji `compile_commands.json` w katalogu głównym, dzięki
której clangd (edytor albo narzędzie LSP agenta) rozumie makra, ścieżki nagłówków i cel PS5 tak jak prawdziwy build.

## Generowanie

```sh
python3 scripts/compile_db.py            # zapisuje compile_commands.json (plik generowany, w .gitignore)
python3 scripts/compile_db.py --check    # kod 1, gdy plik brakuje lub jest nieaktualny
```

Regenerować po dodaniu/usunięciu pliku `.c`, zmianie flag w `scripts/native_app.py` albo w testach (`-D…`), po
`make setup` (inne SDK) lub zmianie artefaktów RADV. Wyjście jest deterministyczne (posortowane, bez dat).

Co zawiera:

| Pliki | Flagi | Źródło flag |
| --- | --- | --- |
| `src/*.c` | `-target x86_64-sie-ps5`, `-isysroot` SDK payloadów, `-DPS5PCGL_NATIVE_APP=1`, mbedTLS, libmspack (`-idirafter`), wariant GPU (`-DPS5PCGL_GPU=1`, `-DVK_NO_PROTOTYPES`, nagłówki RADV) | `native_app.py build` |
| `console/*.c` | jak wyżej (bez GPU) + katalog roboczy z wygenerowanymi nagłówkami (`build/native/…`, `build/performance`) | `native_app.py`, `steam_probe.py`, `performance.py` |
| `tests/*.c` | host `/usr/bin/clang`, `-I src -I tests`, parsery `third_party/prospero-win-parsers`, `ps5-forwarder-format`; `-D…` zebrane z `tests/test_*.py`, które wymieniają dany plik | harnessy testów |

Ścieżki SDK, mbedTLS i RADV pochodzą z `toolchain.lock.json`, `network-deps.lock.json` i `third_party/radv/UPSTREAM.json`;
brakujące katalogi opcjonalne są pomijane. Kompilator w bazie to `clang` z `llvm@18` (lock), a bez niego `/usr/bin/clang`;
clangd i tak używa własnego parsera (np. Apple clangd 21 z `/usr/bin/clangd` działa bez zmian).

`.clangd` wyłącza diagnostyki nieużywanych/brakujących nagłówków (szum przy zwartym stylu) i indeksowanie w tle ekranów
`console/{install,repair,update,reregister}_screen.c` (nagłówki z osadzonymi plikami aplikacji mają ok. 120 MB).

## Sprawdzenie

```sh
clangd --check=src/game_launch.c --check-locations=false   # „All checks completed, 0 errors”
```

Stan 2026-11-16: wszystkie 136 plików `src/*.c` i wszystkie `tests/*.c` — 0 błędów; `console/*.c` — 0 błędów poza
`reregister_screen.c`, gdy `build/native/reregister/reregister_data.h` pochodzi ze starszego buildu (brak `rereg_pic`;
znika po `native_app.py` z ponownym rejestrowaniem). Bez `--check-locations=false` clangd liczy też jako „errors” nieudane
autotesty refaktoryzacji (`tweak: SwapBinaryOperands ==> FAIL`) — to nie są błędy kodu.

## Agenci: LSP zamiast grep

Narzędzie `LSP` w Claude Code potrzebuje serwera dla `.c`. Włącza go wtyczka `clangd-lsp` z marketplace
`claude-plugins-official` (instaluje ją użytkownik: `/plugin` → `clangd-lsp`, potem restart sesji; korzysta z `clangd`
z `PATH`, tu `/usr/bin/clangd`). Bez wtyczki narzędzie zwraca „No LSP server available for file type: .c”.

Gdy serwer działa:

- definicja symbolu: `goToDefinition` (plik, linia, kolumna wystąpienia) zamiast `grep -n nazwa src/*.c`;
- wszystkie użycia: `findReferences` — tylko prawdziwe odwołania (bez komentarzy i podobnych nazw), także między plikami
  po zbudowaniu indeksu w tle (`.cache/clangd/`, w `.gitignore`);
- `documentSymbol` — spis funkcji dużego modułu (np. `network_client.c`) bez czytania całego pliku;
- `incomingCalls`/`outgoingCalls` — kto woła funkcję / co woła;
- `hover` — typ i sygnatura.

Grep zostaje do tekstów, kluczy i18n, komentarzy i plików spoza bazy (Python, `.lang`, dokumentacja).

Sprawdzone 2026-11-16 bezpośrednio przez protokół LSP na `/usr/bin/clangd` (ta sama baza): definicja
`prefix_registries` z wywołania w `src/game_launch.c:1334` → `game_launch.c:1666`; referencje → linie 147, 1334, 1666,
1879, 2008, 2103 (deklaracja, definicja, 4 wywołania).

Test: `tests/test_compile_db.py` (pokrycie każdego `src/*.c`, `console/*.c`, `tests/*.c`, poprawność wpisów, flagi jak
w buildzie, determinizm i `--check`, `clangd --check` małego pliku — pomijany bez clangd lub SDK).
