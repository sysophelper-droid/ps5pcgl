# PL/EN documentation parity

[Polska wersja](../DOCS_PARITY.md)

State: 2026-11-16. The documentation is in two languages (`docs/X.md` + `docs/en/X.md`, in the root `X.md` + `X.en.md` for
`README`, `PLAN`, `PROGRESS`, `THIRD_PARTY`). The Polish version is the source of truth; the English one carries the same
content. The tool `scripts/docs_parity.py` checks what **must not** differ between the languages, and the test
`tests/test_docs_parity.py` (in `make test`) blocks every new mismatch.

## 1. What is compared

| Check | Rule |
| --- | --- |
| `missing` | every file has a counterpart in the other language |
| `counterpart` | every file links to its counterpart |
| `headings` | the same sequence of heading levels (outside code blocks) |
| `tables` | the same number of tables and rows in each table (e.g. the `PROGRESS.md` rows) |
| `fences` | the same number of code blocks with identical content — after removing comments (`# …`, `// …`, `/* … */`, a trailing `(…)` note) and folding `<…>` names and blanks |
| `sha256`, `build_ids` | the same SHA-256 digests (64 hex) and build ids (12 hex) |
| `versions` | the same versions `0.2.0-ps5pcgl.N` (and the former `0.2.0-ps5steam.N`) and `1.N.N` |
| `paths` | the same file paths in `` ` `` (placeholder names `<wersja>`/`<version>` count as equal; `docs/en/X.md` = `docs/X.md`) |
| `links` | the same link targets, modulo the `en/` prefix and `X.en.md` = `X.md`; `#…` anchors ignored |

Sets are compared (hashes, versions, paths, links), so the order and the number of occurrences within a sentence may differ.

## 2. Commands

```sh
python3 scripts/docs_parity.py                  # new mismatches (exit 1 when any)
python3 scripts/docs_parity.py --all --stale    # also allowed and stale list entries
python3 scripts/docs_parity.py docs/X.md        # only this file's pair (give the PL or EN path)
.toolchain/contract-python/bin/python -m unittest tests.test_docs_parity -v
```

When editing a document: change both versions, then run the tool for that pair (a fraction of a second, the whole tree about 1 s).

## 3. Allowlist

`scripts/docs_parity_allow.json` — a list of `{file, check, detail, reason}`. `detail` is the exact text of the report, so a changed
mismatch comes back as a new one; `reason` is mandatory. An entry that no longer matches anything fails the test too (it must be
removed). `missing` and `counterpart` are never allowlisted. The list holds only language differences: diagrams with
translated labels (`PLAN.md`, `docs/PLAN_E_H.md`, `docs/UI_2.md`), each language's sample `.lang` file
(`docs/I18N.md`), pseudo-code and listings with translated descriptions, the preset file name (`preset-mysz`/`preset-mouse`),
placeholder paths without `<…>` (`prefiks/…`, `%Korzeń%…`) and the English gloss of the diagram in `docs/UI_RENDERER.md`.

## 4. First run (2026-11-16)

215 pairs, 266 reports with the first version of the rules. Most were rule noise (translated placeholder names in paths and
comments in code blocks — the rules now skip them). 12 real mismatches in 12 documents were fixed:

| Document | Fix |
| --- | --- |
| `docs/en/GAME_PROFILES.md` | missing paragraph on the v11 record (`.6` mouse bindings, rollback effects), heading v1–v11, decoding rule > 11 |
| `docs/en/RUNTIME_06.md` | missing list of the `.6` package artifacts |
| `docs/en/STEAMSTUB.md` | truncated decision row D6 |
| `docs/en/STEAM_INSTALL_L2_VERIFICATION.md` | missing reference to `dist/known-good/…` in the rollback paragraph |
| `docs/en/GAME_DATA_CLEANUP.md` | broken trials table row (`|` on a new line) |
| `docs/en/research/CODEBASE_MAP.md` | broken header of the views table |
| `docs/GAME_COMPATIBILITY.md` | the AppID note placed inside the table (the table split in two) |
| `docs/research/STEAM_GAME_COUNT.md` | the `common/type` table as in the English version (instead of a sentence) |
| `docs/LOCAL_GAMES.md` | broken `` ` `` / `**` markup in the game key definition |
| `docs/EPIC_INSTALL.md` | link to `EPIC_CLOUD.md` |
| `docs/LOCAL_GAMES.md` | link to `GAME_DATA_CLEANUP.md` |
| `docs/NIGHT_PLAN_2026-11-16.md` | link to `RUNTIME_21.md` |

Allowlist: 24 entries in 11 documents.
