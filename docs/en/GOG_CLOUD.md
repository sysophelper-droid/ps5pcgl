# GOG Cloud and playtime

[Polska wersja](../GOG_CLOUD.md)

Status: stage 2 (2026-10-29), **host only**. Design: `docs/research/GOG_DESIGN.md` §5–6. Code: `src/gog_cloud.c`,
the GOG Cloud thread in `src/download_manager.c` (`gog_cloud_run`), `src/gog_playtime.c`.

## Sync flow

The same UI flow as Steam and Epic Cloud (`download_cloud_sync/resolve/dismiss/status`, before launch and after the session, the list
of pending uploads `cloud-pending.bin`). The provider thread (the same as Epic Cloud, one sync at a time):

1. `gog-game.bin` → `clientId` and the product. No `clientId` = “This game does not save to GOG Cloud.” („Ta gra nie zapisuje stanu w chmurze GOG.”)
2. Copy of the account session (`DownloadGogOps.session`) → `clientSecret` from the meta of the installed build (builds + meta; **never on
   disk**, cleared right after use) → the game client token (`gog_auth_game_token`: the account's refresh token,
   `without_new_session=1`; the game token and `user_id` only in RAM).
3. `remote-config.gog.com/components/galaxy_client/clients/{clientId}?component_version=2.0.45` →
   `content.Windows.cloudStorage`: `enabled: false` = no cloud; no `locations` = `__default`
   (`%LocalAppData%/GOG.com/Galaxy/Applications/<clientId>/Storage/Shared/Files`); ≤ 16 locations.
4. Locations in the game prefix (`prefixes/gog-<n>/drive_c/users/prospero/…`): `<?INSTALL?>` (game folder),
   `<?SAVED_GAMES?>` (`Saved Games`), `<?APPLICATION_DATA_LOCAL?>`/`%LocalAppData%` (`AppData/Local`),
   `<?APPLICATION_DATA_LOCAL_LOW?>`, `<?APPLICATION_DATA_ROAMING?>`/`%AppData%`, `<?DOCUMENTS?>` (`Documents`),
   `%USERPROFILE%`. Existing folders are matched regardless of case; an unknown variable, `..`, `:` → mapping
   error.
5. The list `cloudstorage.gog.com/v1/{user_id}/{clientId}` (404 = empty; an entry with hash `aadd8693…` is skipped; only names
   `<location>/<relative path>` of known locations), local scan (MD5 of the content), baseline.
6. Decision for the whole game:
   - without a baseline: only the console → upload, only the cloud → download, both sides with saves → **conflict**;
   - with a baseline: a change on one side only → transfer that side, both → **conflict**, neither → up to date.
   Conflict = `DL_CLOUD_DECISION` and the choice screen (“Keep PS5 saves” = upload, “Download cloud saves” = download). The choice
   starts the sync again with a forced direction.
7. **Upload**: `PUT …/{location}/{path}` (path encoded as `%XX`), gzip body (deflate with fixed Huffman,
   `mtime 0`), headers `Content-Encoding: gzip`, `Etag` = MD5 of the gzip body, `X-Object-Meta-LocalLastModified` (ISO UTC),
   Galaxy `User-Agent` and `X-Object-Meta-User-Agent`; only files changed since the baseline. `DELETE` for files deleted
   on the console.
8. **Download**: `GET` (gzip unpacked, CRC-32 and size checked), staging in `cloud/gog-<n>/work`, a copy of
   replaced and deleted files in `cloud/gog-<n>/backup`, only then the moves; console files that are not
   in the cloud go to `backup/` and disappear; `mtime` from `X-Object-Meta-LocalLastModified`.
9. After the transfer: list again (cloud hashes of our files) and scan → new baseline.

## Baseline `GCB1`

`cloud/gog-<n>/gog-baseline.bin`: `GCB1`, FNV-1a of `user_id` (a record of another account = no baseline), count, entries {name, MD5
of the local content, cloud `hash` (MD5 of the gzip on the cloud side), size}, CRC-32. The cloud hash and the file MD5 differ (gzip),
which is why we remember both. **UNVERIFIED**: whether the cloud returns our `Etag` in `hash` (trial G8) — the algorithm does not assume it.

## Limits

`GOG_CLOUD_MAX_FILES` 10 000, `GOG_CLOUD_MAX_BYTES` 512 MiB, `GOG_CLOUD_FILE_MAX` 256 MiB (the response buffer grows by
`Content-Length`/doubling, it is not reserved up front), list 4 MiB, `remote-config` 256 KiB, path 1024 B,
depth 32.

## Diagnostics

`cloud.failed 60 + stage` (1 token/secret, 2 remote-config, 3 list, 4 download, 5 local write, 6 scan/mapping,
7 upload, 8 deletion, 9 baseline) with value = HTTP status or a `GOG_CLOUD_E_*` code; `cloud.stage 70 + verdict`
(0 none, 1 up to date, 2 download, 3 upload, 4 conflict) with the number of transferred files. Never tokens, `user_id`,
`clientId`/secret, file names.

## Playtime (`gog_playtime.c`)

- Game start: an entry in the queue `gog-playtime-queue.bin` (private directory; product, runtime session); session end: times from
  the session log (as for Epic). A session < 60 s or > 24 h — removed (no made-up data).
- After the session (GOG Cloud thread, `DL_CLOUD_AFTER_SESSION`) the hook `download_set_gog_playtime_hook(gog_playtime_after_session)`
  sends the closed entries: `POST gameplay.gog.com/games/{product}/users/{user_id}/sessions`
  `{"session_date": <start>, "time": <minutes>}`. 2xx removes; 401/403 stops (the entry stays); 429/5xx/transport
  keeps it (`attempts`, removed after 10); other 4xx remove. Queue ≤ 64, age ≤ 30 days, open entries ≤ 2 days.
- Reading `time_sum` (`gog_playtime_read`, 404 = no data, not zero) for the library is left for the account integration (part A).
- Transport: `gog_playtime_set_transport(gog_cloud_http)` (application); without it uploads wait.
- **Limitation**: with Cloud disabled in the game profile the hook does not run (Epic has `epic_account_playtime_after_session`
  in `ui_bridge_net.c`; for GOG this is a task for part A / the coordinator).

## Host tests

- `tests/test_gog_cloud.py` (3 tests through the download manager and fake `auth.gog.com`, `remote-config.gog.com`,
  `cloudstorage.gog.com`): first upload (gzip, headers), up to date, download with a copy and deletion, `DELETE`, conflict +
  both choices, conflict on the first sync, `enabled: false`, `__default`, no account.
- `tests/test_gog_playtime.py` (3 tests): queue, POST, refusals, limits, reading and the parser.

## PS5 trials

| Trial | Steps | Criterion |
| --- | --- | --- |
| **G8** Cloud | GOG game with cloud → save → exit → (PC with Galaxy, if available) | upload after the session; the save is visible on the PC; a change on the PC → download before launch; conflict → choice screen; check whether the list `hash` = our `Etag` |
| **G8b** Playtime | session ≥ 2 min with an account | after the session `POST` 201 (only codes in the logs), time visible in Galaxy/GOG |
