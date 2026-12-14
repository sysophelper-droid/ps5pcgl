# Public release

[Polska wersja](../RELEASE.md)

The public repository on GitHub and the homebrew catalogs (recompstore.com, prosperostore.net). This document describes
what goes into the repository, how private data is kept out, and what has to be done before a release.

## What is public

| Public | Local only (`.gitignore`) |
| --- | --- |
| `src/`, `console/`, `pe_helpers/`, `packaging/`, `scripts/`, `tests/`, `contract/`, `lang/`, `assets/`, `docker/`, `service/` | `.toolchain/`, `.local/`, `build/`, `dist/`, `logs/`, `.cache/` |
| `third_party/` (the prospero-win fork as a patch series, locks, licenses) | `config/network.json`, `config/server-ca.pem` (this computer's network configuration) |
| `README.md` (EN, the GitHub default), `README.pl.md`, `THIRD_PARTY.md`, `LICENSE` | `CLAUDE.md`, `.claude/`, `PROGRESS*`, `PLAN*` |
| Technical documentation `docs/X.md` + `docs/en/X.md` | `docs/research/`, `NIGHT_PLAN_*`, `MORNING_*`, `BACKLOG*`, `PLAN_*`, `IMPLEMENTATION_LOG*`, `*_VERIFICATION.md` |

Links from the public documentation to local files were turned into plain text.

## Local data

- `.local/console.env` — addresses for the scripts (`PS5_HOST=…`, `LOG_HOST=…`); read by `scripts/local_env.py`,
  environment variables take precedence.
- `.local/leak_terms.txt` — private words that must not appear in published files (one per line, case-insensitive).
  Used by the scanner and the tests (`tests/leak_terms.py`); the list itself is never published.
- `config/network.json` and `config/server-ca.pem` — created by `python3 scripts/service.py setup --host … --ps5 …`;
  without them the build stops with a readable error.

## Leak scanner

`python3 scripts/leak_scan.py` checks the files git would publish: private IPv4 addresses, home paths, MAC addresses,
words from `.local/leak_terms.txt`, files from private paths and files over 8 MiB. The hooks `.githooks/pre-commit`
(`--staged`) and `.githooks/pre-push` (`--pushed`) are enabled with `git config core.hooksPath .githooks`. The
documentation writes `$PS5_HOST` and `$LOG_HOST` instead of addresses.

## Store requirements

| Store | Requirements |
| --- | --- |
| prosperostore.net | A native title (`eboot.bin`, `sce_sys/param.json`), a `.zip` with the `<TITLEID>/` folder at the top, from a published GitHub release of a public repository; a new tag and a new asset for every version (no `latest`); `contentVersion` raised; an own Title ID (not someone else's); a square icon 512×512 (min. 256), up to 2 MiB; a license that allows redistribution; submitted as a PR with `apps/<TITLEID>.json` from the repository owner's account |
| recompstore.com | A link to the GitHub repository, a description and pictures; no game files |

**ProsperoStore** (catalogue `darkxex/ps5-homebrew-catalog`), since 1.4.0:

- The catalogue tooling reads `contentVersion` from the repository's `sce_sys/param.json` at the release tag (preferring the
  one next to `sce_sys/icon0.png` when `icon_url` is a raw.githubusercontent.com address ending in `/sce_sys/icon0.png`). So
  the repository carries `packaging/sce_sys/param.json` with the real `contentVersion` of the `VERSION` version and next to
  it the icon `packaging/sce_sys/icon0.png` (512×512 PNG, the bytes of `render_icon` in `scripts/native_app.py`);
  `tests.test_update` guards both, and `native_app.py release` stops when they drift apart.
- The catalogue bot proposes moving to the newest release, **prereleases included**, looking for the asset named like the
  listed one with the version changed (`PPSA99587-1.3.0.zip` → `PPSA99587-<new>.zip`). Prereleases therefore carry the asset
  `PPSA99587-X.Y.Z-test.zip` (`native_app.py release --prerelease`), stable releases `PPSA99587-X.Y.Z.zip`
  ([VERSIONING.md](VERSIONING.md) §4).

## Before the first release

1. ~~A release build without this computer's addresses~~ — `python3 scripts/native_app.py release`: no `--log-host`, a
   `127.0.0.1` network configuration and no local CA (`network_deps.RELEASE_NETWORK`), result
   `dist/release/PPSA99587-<version>.zip` with the `PPSA99587/` folder at the top and a `.sha256` file.
2. ~~`contentId` without the `UP9000` prefix~~ — since 1.2.13 `XX0000-PPSA99587_00-PS5PCGL000000001`.
3. ~~The runtime downloaded by the app, with an own Title ID instead of upstream's `PPSA99995`~~ — built (1.3.0), runtime
   download and self-update confirmed on the console on 2026-12-13: the runtime inside title `PPSA99587` (`pw.bin` in the app zip), download from the
   `runtime-0.2.0-ps5steam.36` release ([RUNTIME_FETCH.md](RUNTIME_FETCH.md)), app self-update ([APP_UPDATE.md](APP_UPDATE.md)).
   Since 2026-12-13 the repository is public; releases `v1.3.0` (Latest) and `runtime-0.2.0-ps5steam.36` published,
   `v1.3.1` as a prerelease.
4. ~~Runtime `.33`: pin the fork after the changed test vectors of patch 0084~~ — done in `0.2.0-ps5steam.33`
   ([RUNTIME_33.md](RUNTIME_33.md)).
5. ~~`python3 scripts/leak_scan.py` without findings, `make test` green, a check of a clone with only the tracked files~~ —
   done 2026-12-13: full `make test` on the 1.4.1 tree (`af4b7b6`) 2602 tests OK (13 skipped).
   State 2026-12-13 (1.3.1 tree): scanner 0 findings; `make test` on the 1.3.0 tree — 2594 tests, 12 failures, all
   pre-existing: 11 from runtime `.36` not being pinned (empty `eboot_build_id`), and the twelfth,
   `test_runtime23.Runtime23Children.test_project_scripts`, expects an obsolete hard-coded command copying `pw_child.elf`
   from `dist/PPSA99995` (the build script now copies from `$dist`) — that one keeps failing after the pin too; fixed
   2026-12-13: `.36` pinned ([RUNTIME_36.md](RUNTIME_36.md)) and the test matched to the script — `test_runtime*` 662 OK. Clone with only the tracked files:
   `93b17d6` (a separate worktree: scanner 0, that stage's tests 62/62) and a clean clone of `a8b3959` (without `.local/`) —
   the CI steps passed: `modules_map.py --check`, `docs_parity.py` (120 pairs, 0 mismatches), `i18n.py check` 100/100,
   `leak_scan.py` on 1382 files — 0 findings.
6. A 512×512 icon, a one-sentence description, release notes, tag `vX.Y.Z` and the `.zip` `PPSA99587-X.Y.Z.zip`.
   State 2026-12-13: tag, zip and notes published (`v1.3.0` Latest, `v1.3.1` prerelease, `runtime-0.2.0-ps5steam.36`); `sce_sys/icon0.png` in the 1.3.0 zip is a 512×512 PNG, 12 893 B; the repository description on GitHub is
   set (one sentence: "Homebrew for a jailbroken PS5 that runs Windows PC games you own from Steam, Epic Games, GOG and local
   folders.").

## Runtime release — checklist (since 1.4.2)

Issue #1: the release `runtime-0.2.0-ps5steam.36` had no Wine prefix template, so for users without a deploy from a Mac no
game started, while everything worked on the author's console (template uploaded by `runtime_deploy.py`). Before publishing
a runtime release or an app with a new pin:

1. `python3 scripts/runtime_build.py publish` — the release folder has **6 assets**: the runtime zip, the template zip
   `ps5pcgl-template-<version>.zip`, `ps5pcgl-runtime.json` (up to `.36` `ps5steam-runtime.json`), `release.json`, `SHA256SUMS`, `SOURCES.txt`; `release.json`
   and `src/runtime_pin_data.h` carry the `template_*` fields ([RUNTIME_FETCH.md](RUNTIME_FETCH.md) §11).
2. Asset digests in `SHA256SUMS` = `release.json` = the app's pin; after a repeated `publish` the runtime zip of an already
   published release must keep its digest (apps released earlier pin it).
3. **From-scratch check** (no files uploaded from a computer): `tests.test_runtime_fetch`
   (`test_from_scratch_runtime_and_template_then_the_launch_finds_the_template` — empty data folder, runtime and template
   downloaded from a local release, status check, prefix prepared from the template as at a game start) and on the console:
   the template folder moved aside (or a console without a Mac deploy) → "Play" → download → the game starts.
4. After publishing: the GitHub release's asset list matches item 1 (`gh release view runtime-<version>`).
5. **Mandatory before publishing an app release** (since 1.4.3, runtime `.37` review): both pinned assets downloaded from
   their GitHub URLs and compared with `src/runtime_pin_data.h` — `python3 scripts/release_check_runtime_assets.py` (HTTPS,
   no token; size and SHA-256 of the runtime zip and the template zip). Exit code 1 = the runtime release is not uploaded or
   differs from the pin: do not publish the app (the app package and the host tests cannot see it — they use local files).
   **Automatic** (`.37` review 2): `scripts/native_app.py release` (stable and `--prerelease`) runs this script before the
   build and produces no release zip unless it exits 0. `--skip-runtime-asset-check` skips the check — for tests only,
   never for a published release.
6. **Names** (from `.37`, decision of 2026-12-14): version `0.2.0-ps5pcgl.N`, tag `runtime-0.2.0-ps5pcgl.N`, assets
   `ps5pcgl-runtime-<version>.zip`, `ps5pcgl-template-<version>.zip`, `ps5pcgl-runtime.json`. The published releases
   `runtime-0.2.0-ps5steam.N` (up to `.36`) stay unchanged — never rename a published release or its assets
   ([REBRAND.md](REBRAND.md), [RUNTIME_37.md](RUNTIME_37.md) §11).
