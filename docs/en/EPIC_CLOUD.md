# Epic B — Epic cloud saves (before launch and after the session)

[Polska wersja](../EPIC_CLOUD.md)

Design: `docs/research/DESIGN_H.md` §3 "Cloud Epic", protocol: `docs/research/EPIC_RESEARCH.md` §5, module `src/epic_cloud.c`.
Implementation: 2026-10-26, night (step 8 / Epic B). Acceptance: `docs/EPIC_CLOUD_VERIFICATION.md`.

## Flow

The same UI flow as Steam Cloud (`download_cloud_sync/resolve/dismiss/status`, the choice screen on conflict,
the “Cloud sync” („Synchronizacja chmury”) switch in the game profile, `cloud-pending.bin`). For an Epic game the sync runs on
**its own thread** (without the Steam CM):

1. The game's `epic-game.bin` → `CloudSaveFolder` (missing → state “This game does not save to Epic Cloud.” („Ta gra nie zapisuje stanu w chmurze Epic.”)).
2. Variable expansion in the game prefix (`{AppData}` = `drive_c/users/prospero/AppData/Local`, `{UserDir}`,
   `{InstallDir}`, `{EpicId}`…; case handling as in Windows).
3. The `savesync` list (token from the session copy), a local scan with the `CloudIncludeList/CloudExcludeList` filters, the baseline
   `cloud/epic-<n>/epic-baseline.bin` (digest of the save set + manifest name after the last successful sync +
   FNV-1a digest of the Epic account identifier, format `EPCB2`). A baseline of another account (or of the old format) is
   ignored — the saves of one account are never evaluated against another account's cloud (review fix 2026-10-26).
4. Decision (`epic_cloud_decide`): both sides changed since the baseline → **conflict** (choice screen: “Keep PS5 saves”
   = upload, “Download cloud saves” = download); without a baseline — the Legendary rule (60 s).
5. Download: verification of the manifest, chunks and files, a copy of replaced files to `cloud/epic-<n>/backup`,
   staging in `…/work`; upload: manifest + 1 MiB chunks via `writeLink`. After success — a new baseline.
6. After the session (`AFTER_SESSION`) the game goes onto the list of pending uploads until the sync succeeds.

Messages: `download_cloud_message` (in Polish, with the name “Epic Cloud” („chmura Epic”)); errors mapped to the UI `STEAM_CLOUD_E_*` codes.
Diagnostics: `cloud.failed 40+stage` (code `EPIC_CLOUD_E_*`), `cloud.stage 50+verdict` (number of files), without file names,
accounts or links.

## Night decisions (for review)

1. Pending Epic uploads are saved without an account (account 0 = any) — the list does not know the Epic account; the safeguard
   is the account-bound baseline (another account = no baseline = the Legendary rule).
2. A single-level backup (`backup/` overwritten at the next download), as in the `epic_cloud` module.
3. Epic sync works only with a logged-in Epic account (`ENOTCONN` otherwise) — the UI skips it as with Steam.


## Offline cloud at game launch (2026-10-26)

A pre-game sync that cannot start (`ENOTCONN`: no account/connection) or ends with a
transport / "not ready" error (`STEAM_CLOUD_E_TRANSPORT`, `STEAM_CLOUD_E_NOT_READY` → `UiCloud.offline`) does not stop the launch:
the step is skipped, a note appears on the launch screen; the post-session upload goes onto the pending list and is retried later.

## Case in save names (2026-10-27, item 5 of the night plan)

Windows games are case-insensitive, the console file system is not. The same rule as `fold_dirs` in Steam Cloud
(`src/steam_cloud.c`, ETS2 2026-10-26):

- **Download** (`fold_name` in `epic_cloud_download`, before the target locations are checked): each component of a name from the manifest
  takes the spelling of an existing folder/file in the saves directory that differs only in case (the exact spelling
  takes precedence, then the first in byte order). A new folder written in the manifest in two ways is created once
  (the spelling of the first file). A file with a different spelling is replaced in place (a copy in `backup/` under the name on disk);
  a folder with the same name as a cloud file blocks the download before any change (as in Windows).
- The set digest after a download is computed from the names on disk — the next check (local scan) gives the same digest,
  without a false "changed on the console".
- **Upload**: a set that Windows cannot hold (two names equal regardless of case or a file named
  like another file's folder) is rejected (`EPIC_CLOUD_E_PATH` → the "mapping" message), nothing is uploaded — such a
  manifest would be rejected by every download. Folders with two spellings containing different files are uploaded unchanged (in Windows they are
  one folder).
- The `CloudIncludeList/CloudExcludeList` filters and the `CloudSaveFolder` expansion already ignored case before.

Tests (a "Case-sensitive APFS" image via `hdiutil`): `test_download_joins_existing_folders_and_files_spelled_in_another_case`,
`test_upload_refuses_sets_windows_cannot_hold` in `tests/test_epic_cloud.py`.
