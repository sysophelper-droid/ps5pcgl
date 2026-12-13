# Contributing

[Wersja polska](CONTRIBUTING.pl.md)

## Before you commit

```sh
git config core.hooksPath .githooks
python3 scripts/leak_scan.py
```

The pre-commit hook scans staged files. The pre-push hook checks files being pushed. The scanner can also take a list of files as arguments. Keep personal search terms in the optional, gitignored `.local/leak_terms.txt`, one term per line. Use `$PS5_HOST` and `$LOG_HOST` in examples and keep real addresses in your local configuration. Redact tokens, QR and exchange codes, account identifiers, and personal paths before sharing diagnostics.

## Code style

Follow the surrounding C11 code and keep changes focused. Start new project-owned C modules with `SPDX-License-Identifier: GPL-3.0-or-later` and put the bilingual `Module(<group>): <English> | <Polish>` line directly below it in each new C source. Run `python3 scripts/modules_map.py` when a change affects the generated module maps. Make input limits explicit, route large allocations through `memory_budget`, and use stable error codes and counters in diagnostics.

## Interface text

Add each UI key to `lang/pl.lang` and `lang/en.lang`. Use complete messages with matching named parameters and the plural forms required by each language. Resolve the active language on the UI thread through `i18n_text` and `I18N_FORMAT`. Pass keys and arguments from worker threads, or use the thread-safe built-in lookup for an explicit language. Regenerate the headers with `codegen` and keep `login.*` and `lan.*` in the built-in catalogs. [Internationalization rules](docs/en/I18N.md)

```sh
python3 scripts/i18n.py codegen
python3 scripts/i18n.py check
python3 scripts/i18n.py extract --check
```

## Tests

Run the host suite with `make test`. For a focused change, run the relevant module. This command runs the Steam catalog tests.

```sh
make contract-setup
.toolchain/contract-python/bin/python -m unittest tests.test_steam_catalog -v
```

Include the checks you ran in your pull request. For console behavior, include the PS5 firmware, the app and runtime versions, and the result of the console test when available.

## Documentation

Update Polish and English together, link the counterparts, and keep commands, versions, tables, and references in sync. Technical documents pair `docs/X.md` with `docs/en/X.md`. Follow the existing language suffixes for root files. Run `python3 scripts/docs_parity.py` before submitting. Review the changelog and contributing guide in both languages as well, since the parity script has a fixed list of root pairs.
