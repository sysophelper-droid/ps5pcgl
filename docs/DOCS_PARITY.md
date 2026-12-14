# Zgodność dokumentacji PL/EN

[English version](en/DOCS_PARITY.md)

Stan: 2026-11-16. Dokumentacja jest w dwóch językach (`docs/X.md` + `docs/en/X.md`, w katalogu głównym `X.md` + `X.en.md`
dla `README`, `PLAN`, `PROGRESS`, `THIRD_PARTY`). Wersja polska jest źródłem prawdy; angielska ma tę samą treść. Narzędzie
`scripts/docs_parity.py` sprawdza to, co między językami **nie może** się różnić, a test `tests/test_docs_parity.py`
(w `make test`) blokuje każdą nową niezgodność.

## 1. Co jest porównywane

| Sprawdzenie | Reguła |
| --- | --- |
| `missing` | każdy plik ma odpowiednik w drugim języku |
| `counterpart` | każdy plik linkuje do swojego odpowiednika |
| `headings` | ta sama sekwencja poziomów nagłówków (poza blokami kodu) |
| `tables` | ta sama liczba tabel i wierszy w każdej tabeli (np. wiersze `PROGRESS.md`) |
| `fences` | ta sama liczba bloków kodu i identyczna treść — po zdjęciu komentarzy (`# …`, `// …`, `/* … */`, notka `(…)` na końcu linii), ujednoliceniu nazw `<…>` i odstępów |
| `sha256`, `build_ids` | te same skróty SHA-256 (64 hex) i identyfikatory buildów (12 hex) |
| `versions` | te same wersje `0.2.0-ps5pcgl.N` (i dawne `0.2.0-ps5steam.N`) oraz `1.N.N` |
| `paths` | te same ścieżki plików w `` ` `` (nazwy zastępcze `<wersja>`/`<version>` traktowane jako równe; `docs/en/X.md` = `docs/X.md`) |
| `links` | te same cele odnośników, z dokładnością do prefiksu `en/` i `X.en.md` = `X.md`; kotwice `#…` pominięte |

Porównywane są zbiory (hashe, wersje, ścieżki, odnośniki), więc kolejność i liczba wystąpień w zdaniu mogą się różnić.

## 2. Polecenia

```sh
python3 scripts/docs_parity.py                  # nowe niezgodności (kod 1, gdy są)
python3 scripts/docs_parity.py --all --stale    # także dozwolone i nieaktualne wpisy listy
python3 scripts/docs_parity.py docs/X.md        # tylko para tego pliku (podać ścieżkę PL albo EN)
.toolchain/contract-python/bin/python -m unittest tests.test_docs_parity -v
```

Przy edycji dokumentu: zmienić obie wersje, potem uruchomić narzędzie dla tej pary (ułamek sekundy, cały katalog ok. 1 s).

## 3. Lista wyjątków

`scripts/docs_parity_allow.json` — lista `{file, check, detail, reason}`. `detail` to dokładny tekst zgłoszenia, więc zmieniona
niezgodność wraca jako nowa; `reason` jest obowiązkowy. Wpis, który niczego już nie dopasowuje, też przerywa test (trzeba go
usunąć). `missing` i `counterpart` nigdy nie trafiają na listę. Na liście są tylko różnice językowe: diagramy z
przetłumaczonymi etykietami (`PLAN.md`, `docs/PLAN_E_H.md`, `docs/UI_2.md`), przykładowy plik `.lang` każdego języka
(`docs/I18N.md`), pseudokod i listingi z przetłumaczonymi opisami, nazwa pliku presetu (`preset-mysz`/`preset-mouse`),
ścieżki zastępcze bez `<…>` (`prefiks/…`, `%Korzeń%…`) i angielska glosa diagramu w `docs/UI_RENDERER.md`.

## 4. Pierwsze uruchomienie (2026-11-16)

215 par, 266 zgłoszeń przy pierwszej wersji reguł. Większość okazała się szumem reguł (przetłumaczone nazwy zastępcze w
ścieżkach i komentarze w blokach kodu — reguły je teraz pomijają). Naprawiono 12 rzeczywistych niezgodności w 12 dokumentach:

| Dokument | Naprawa |
| --- | --- |
| `docs/en/GAME_PROFILES.md` | brakujący akapit o rekordzie v11 (przypisania myszy `.6`, skutki wycofania), nagłówek v1–v11, reguła dekodowania > 11 |
| `docs/en/RUNTIME_06.md` | brakująca lista artefaktów pakietu `.6` |
| `docs/en/STEAMSTUB.md` | obcięty wiersz decyzji D6 |
| `docs/en/STEAM_INSTALL_L2_VERIFICATION.md` | brakujący odnośnik do `dist/known-good/…` w akapicie o wycofaniu |
| `docs/en/GAME_DATA_CLEANUP.md` | rozbity wiersz tabeli prób (`|` w nowej linii) |
| `docs/en/research/CODEBASE_MAP.md` | rozbity nagłówek tabeli widoków |
| `docs/GAME_COMPATIBILITY.md` | notka o AppID wstawiona w środek tabeli (tabela rozcięta na dwie) |
| `docs/research/STEAM_GAME_COUNT.md` | tabela typów `common/type` jak w wersji angielskiej (zamiast zdania) |
| `docs/LOCAL_GAMES.md` | zepsute znaczniki `` ` `` / `**` w definicji klucza gry |
| `docs/EPIC_INSTALL.md` | odnośnik do `EPIC_CLOUD.md` |
| `docs/LOCAL_GAMES.md` | odnośnik do `GAME_DATA_CLEANUP.md` |
| `docs/NIGHT_PLAN_2026-11-16.md` | odnośnik do `RUNTIME_21.md` |

Wyjątki: 24 wpisy w 11 dokumentach.
