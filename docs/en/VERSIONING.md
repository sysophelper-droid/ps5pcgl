# App version number

[Polska wersja](../VERSIONING.md)

Since 2026-11-02 the app has a **version number** next to the build ID. The first numbered version: **1.0.0**.

## 1. Version and build

| | Version | Build |
| --- | --- | --- |
| Form | `MAJOR.MINOR.PATCH` (e.g. `1.0.0`) | 12 hex characters (e.g. `a44672558143`) |
| Source | the `VERSION` file in the root folder — changed by hand for a release | SHA-256 digest of the sources, the diagnostics configuration, the variant and the version (`scripts/ps5.py`) |
| Meaning | for people: what changed between releases | for tools: exactly which binary |

- **MAJOR** — incompatible changes (e.g. a data format without migration, different console requirements).
- **MINOR** — new features (e.g. interface sounds, a new platform).
- **PATCH** — fixes without new features.
- PS5 format limits: MAJOR ≤ 99, MINOR and PATCH ≤ 999 (`contentVersion`), and for the `.pkg` MINOR ≤ 99 (§2).
  `scripts/ps5.py app_version()` refuses any other form (no `v`, no suffixes, no leading zeros).
- The same code with another version has another build (the version is part of the digest).

## 2. Where the version shows

- **App:** Settings → Application → the first row “App version” (up to 1.4.2 the last row of Settings) („Wersja aplikacji”): `1.0.0 (build a44672558143)`; information only
  (✕ and ←/→ do nothing). The footer of the screens still shows the build alone.
- **`build_info.h`:** `PS5PCGL_VERSION` next to `PS5PCGL_BUILD_ID`; in code through `src/app_version.h` (host tests without a
  build: `0.0.0-dev`, build `host`).
- **`sce_sys/param.json`:** `contentVersion` = `MM.mmm.ppp` (1.0.0 → `01.000.000`; previously a fixed `01.000.003`),
  `masterVersion` unchanged (`01.00`). `native_app.py build` writes it from the template `packaging/sce_sys/param.json`.
- **`dist/build-info.json`, `dist/native-build-info.json`:** the `version` and `content_version` fields.
- **The `.pkg`:** name `PS5-PC-Game-Launcher-<version>.pkg`, package version `MAJOR.MINOR` (`01.00`), `pkg-build-info.json`
  ([PACKAGING.md](PACKAGING.md)).
- **The `PROGRESS.md` journal:** a deployment gives the version and the build (e.g. “1.0.0 / `a44672558143`”).

The app's startup notification (since 1.2.20) shows “PS5 PC Game Launcher v<version>” and, when the private runtime is
selected, a second line “Runtime <runtime version>”. The fixed marker “PS5 PC Game Launcher: ELF dziala! Build …” stays only in
the ELF file (tools and tests look for it there) and in the console payloads' notifications (installer, updater, repair).

Keep app and runtime versions unchanged between local test builds until release. Use build IDs and SHA-256 digests to distinguish builds.

## 3. Releasing a new version

1. Change `VERSION` (e.g. `1.1.0`).
2. An entry in `PROGRESS.md` and `PROGRESS.en.md` (version, build, what is new).
3. `packaging/sce_sys/param.json`: this version's `contentVersion` (`1.4.0` → `01.004.000`) — catalogues read it from the
   repository at the release tag ([RELEASE.md](RELEASE.md)); `tests.test_update` fails when it differs from `VERSION`. The
   build still writes `contentVersion` from `VERSION`.
4. `python3 scripts/native_app.py release` — the archive `dist/release/PPSA99587-X.Y.Z.zip` for the GitHub release (the `.pkg` package does not start, [PACKAGING.md](PACKAGING.md)); for your own console `update` as before.

## 4. One release channel

The user's decision of 2026-12-23 (from 1.4.8): every release is a regular GitHub release marked "Latest". There are no prereleases and no
test channel. The app offers the highest version above the installed one ([APP_UPDATE.md](APP_UPDATE.md)).

| Change | Number | Example |
| --- | --- | --- |
| Fixes and small changes | PATCH + 1 | 1.4.8, 1.4.9 |
| New features | MINOR + 1, PATCH = 0 | 1.5.0 |

- Tag `vX.Y.Z`, never `latest` in the name; every release has a new tag and a new file `PPSA99587-X.Y.Z.zip` (`native_app.py release`,
  [RELEASE.md](RELEASE.md)).
- Publishing: `gh release edit vX.Y.Z --draft=false --latest`. Runtime releases: regular, with `--latest=false`.
- The runtime first, then the app: the app downloads the pinned runtime right after the start.
- **Older versions:** 1.3.0–1.4.7 see a regular release on both channels, so they will offer 1.4.8. The releases 1.3.1–1.4.7 with a `-test` asset
  stay on GitHub as prereleases. From 1.4.8 the app does not offer them and ignores a saved choice of the test channel.
