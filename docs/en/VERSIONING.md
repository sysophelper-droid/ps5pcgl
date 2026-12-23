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
4. `python3 scripts/native_app.py release` — the archive `dist/release/PPSA99587-X.Y.Z.zip` (a prerelease: `--prerelease` →
   `PPSA99587-X.Y.Z-test.zip`, §4) for the GitHub release (the `.pkg` package does not start, [PACKAGING.md](PACKAGING.md)); for your own console `update` as before.

## 4. Release channels on GitHub

User decision of 2026-12-13 (since 1.3.0). The app picks an update as described in [APP_UPDATE.md](APP_UPDATE.md): the
stable channel sees only regular releases, the test channel (Settings → Application → Test channel; up to 1.4.2 in the “App update” menu) also prereleases; the
highest version above the installed one always wins.

| Channel | GitHub release | Number | Example |
| --- | --- | --- | --- |
| Test (daily updates) | prerelease, not "Latest" | PATCH + 1 | 1.3.1, 1.3.2, 1.3.3 … |
| Stable | regular release, "Latest" | MINOR + 1, PATCH = 0 | 1.4.0, then 1.5.0 |

- After a stable release `X.Y.0` the next prereleases are `X.Y.1`, `X.Y.2` … until the next stable `X.(Y+1).0`.
- A console on the test channel also gets every stable release (it is higher than the last prerelease).
- Tag `vX.Y.Z`, never `latest` in the name; every release has a new tag and a new file ([RELEASE.md](RELEASE.md)). Asset of a
  stable release: `PPSA99587-X.Y.Z.zip` (`native_app.py release`); of a prerelease: `PPSA99587-X.Y.Z-test.zip`
  (`native_app.py release --prerelease`, since 1.4.0; `v1.3.1` renamed). Reason: the ProsperoStore catalogue bot proposes
  moving to the newest release **including prereleases** and looks for the asset named like the listed one with the version
  changed (`PPSA99587-1.3.0.zip` → `PPSA99587-<new>.zip`) — a different name keeps test builds out of the catalogue.
  The app on the test channel accepts both (`-test` first), a stable release only the name without `-test`
  ([APP_UPDATE.md](APP_UPDATE.md) §2).
- Publishing a prerelease: `gh release edit vX.Y.Z --draft=false --prerelease --latest=false`; a stable one:
  `gh release edit vX.Y.0 --draft=false --latest`.
