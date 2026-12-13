# Współpraca

[English version](CONTRIBUTING.md)

## Przed commitem

```sh
git config core.hooksPath .githooks
python3 scripts/leak_scan.py
```

Hak pre-commit skanuje pliki przygotowane do commita, a pre-push sprawdza wypychane pliki. Skaner może też przyjąć listę plików jako argumenty. Prywatne słowa zapisuj po jednym w wierszu w opcjonalnym pliku `.local/leak_terms.txt` ignorowanym przez Gita. W przykładach używaj `$PS5_HOST` i `$LOG_HOST`, a prawdziwe adresy trzymaj w lokalnej konfiguracji. Przed udostępnieniem diagnostyki usuń tokeny, kody QR i wymiany, identyfikatory kont oraz prywatne ścieżki.

## Styl kodu

Trzymaj się stylu sąsiedniego kodu C11 i ogranicz zmiany do zadania. Nowe własne moduły C zacznij od `SPDX-License-Identifier: GPL-3.0-or-later`. Bezpośrednio pod nim w każdym nowym pliku źródłowym C umieść dwujęzyczny wiersz `Module(<group>): <English> | <Polish>`. Jeśli zmiana wpływa na generowane mapy modułów, uruchom `python3 scripts/modules_map.py`. Jawnie określaj limity danych wejściowych, przydzielaj duże bufory przez `memory_budget`, a do diagnostyki używaj stałych kodów błędów i liczników.

## Teksty interfejsu

Dodaj każdy klucz interfejsu do `lang/pl.lang` i `lang/en.lang`. Używaj pełnych komunikatów z tymi samymi nazwanymi parametrami i formami liczby mnogiej właściwymi dla danego języka. Tekst w aktywnym języku pobieraj w wątku UI przez `i18n_text` i `I18N_FORMAT`. Z wątków roboczych przekazuj klucze i argumenty lub używaj bezpiecznego wątkowo odczytu z wbudowanego katalogu dla jawnie wskazanego języka. Wygeneruj nagłówki za pomocą `codegen` i zachowaj `login.*` oraz `lan.*` we wbudowanych katalogach. [Zasady internacjonalizacji](docs/I18N.md)

```sh
python3 scripts/i18n.py codegen
python3 scripts/i18n.py check
python3 scripts/i18n.py extract --check
```

## Testy

Uruchom zestaw testów na komputerze poleceniem `make test`. Przy zmianie ograniczonej do jednego obszaru uruchom odpowiedni moduł. Poniższe polecenie uruchamia testy katalogu Steam.

```sh
make contract-setup
.toolchain/contract-python/bin/python -m unittest tests.test_steam_catalog -v
```

W opisie pull requesta podaj wykonane kontrole. Przy zmianach zachowania na konsoli podaj wersję oprogramowania PS5, wersje aplikacji i runtime'u oraz wynik próby na konsoli, jeśli jest dostępny.

## Dokumentacja

Aktualizuj polską i angielską wersję razem, linkuj je wzajemnie i zachowuj zgodność poleceń, wersji, tabel i odnośników. Dokumenty techniczne tworzą pary `docs/X.md` i `docs/en/X.md`. W katalogu głównym stosuj nazwy plików zgodne z istniejącymi parami. Przed zgłoszeniem zmian uruchom `python3 scripts/docs_parity.py`. Przejrzyj też oba języki historii zmian i przewodnika współpracy, ponieważ skrypt sprawdza ustaloną listę par z katalogu głównego.
