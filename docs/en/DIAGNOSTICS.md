# PS5 PC Game Launcher (formerly PS5Steam) application diagnostics

[Polska wersja](../DIAGNOSTICS.md)

## Scope

The logger records entry into the application, the result of displaying the notification and a controlled
exit. It has the levels INFO, WARN and ERROR. It does not capture loader or kernel crashes;
the sending stages are recorded separately by the program on the Mac. A missing final entry may mean
the application was interrupted or a datagram was lost, so it is not on its own proof of a crash.

The application code logs only events from a closed list, plus numbers. There is no interface
that accepts arbitrary request text, a password, a token, cookies or Steam account data.
We do not collect the console's serial number. We do not store logs on the PS5.

The event `navigation.focus` (since task 20) has `result` = view number
0–10 and `error` = selection index 0–11. In this event the `error` field
does not mean an execution error; the level stays INFO. The event contains no
game names or identifiers. [Screen map](APP_NAVIGATION.md).

## Automatic test on the console

Start the ELF loader, then on the Mac:

```sh
PS5_HOST=$PS5_HOST make diagnose
```

The receiver is started **before** the payload is sent. The Mac's address is chosen
based on the route to the given console and built into the ELF. Changing the address, the port,
the self-test mode or the sources changes the build ID. The console sends logs only to that address;
we do not use broadcast or network scanning.

Default ports: TCP loader 9021, UDP logs 9022. They can be changed explicitly:

```sh
PS5_HOST=$PS5_HOST PS5_PORT=9021 PS5_LOG_PORT=9022 make diagnose
```

Reception lasts at most 20 seconds after the transfer attempt finishes and ends earlier
if the full sequence from `app.start` to `app.exit` arrives. A different limit, at most
60 seconds, can be given directly: `python3 scripts/ps5.py diagnose --host $PS5_HOST --timeout 30`.
A successful TCP transfer is not a result of the application running.

## WARN and ERROR test

```sh
PS5_HOST=$PS5_HOST PS5_DIAG_SELFTEST=1 make diagnose
```

This variant emits the additional `selftest.warning` and `selftest.error`. Both have
`simulated: true`; they do not mean a console error and do not change the correct exit
code. A real notification error gets the event `notification.failed`,
`simulated: false` and a non-zero application exit code. After the tests we go back to the regular
`make diagnose` without the self-test variable.

## Manual sending through pldmgr

### pldmgr 0.6.3 API

On the user's console pldmgr exposes HTTP port 8084, and TCP port 9021
is not reachable from the Mac. For this configuration:

```sh
PS5_HOST=$PS5_HOST PS5_TRANSPORT=pldmgr make diagnose
```

The script checks the manager's version, uploads its own file with a name containing the build ID
and launches the corresponding slot. It does not modify autostart or other payloads.
When the same build is repeated, it reuses the existing slot. Files added by this
operation remain on pldmgr's list of local payloads.

For local imports pldmgr did not expose a checksum field. In that case we log the checksum of the
local file and the upload confirmation, explicitly with `remote_checksum_verified: false`.
Confirmation of code execution is only a received log containing the expected build,
not an HTTP 200 alone. If the manager exposes a checksum and it differs, the file is not launched.

In this mode we additionally record the stages `pldmgr.upload.start`,
`pldmgr.upload.accepted`, `pldmgr.launch.requested` and `pldmgr.launch.accepted`.
Pldmgr connects to the local loader itself. If it returns HTTP 500 because the loader
is unavailable, the report does not count it as an error of our application.

The API contract was checked in the sources corresponding to the console's build:
[pldmgr 3f881e8 — HTTP Access Contract](https://github.com/itsPLK/ps5-payload-manager/blob/3f881e8/DEVELOPMENT.md#http-access-contract).
The required POST method and the header `X-PLDMGR-Request: 1` comply with this contract.

### Pointing to the file manually

If the TCP loader is disabled, you can launch the ELF with the payload manager.
First build it with the current Mac address (below, the address used during preparation):

```sh
PS5_LOG_HOST=$LOG_HOST make
PS5_HOST=$PS5_HOST make capture
```

While listening, launch the current `dist/ps5pcgl-hello.elf` (before item 67: `ps5steam-hello.elf`) on the PS5 through pldmgr.
`make capture` listens on UDP 9022 and expects the build number from the current manifest.
It does not send the file and does not enable the jailbreak. Without `PS5_HOST` it can receive datagrams
from any address, still filtering by schema and build; specifying the console is recommended.
The Mac and the PS5 must be able to communicate on the LAN; the Mac's firewall must allow UDP reception
by the Python process.

## Format and files

Each application entry is a single JSON object. Fields:

| Field | Meaning |
| --- | --- |
| `app`, `schema` | Fixed name (`ps5pcgamelauncher`; logs from before item 67: `ps5steam`, the validator accepts both) and the protocol version |
| `build`, `sdk` | Code / configuration identifier and SDK version |
| `run` | Identifier of a single run, based on the PID and the clock; not a secret and not an account identifier |
| `seq` | Sequential number of the event within a run, starting from 1 |
| `elapsed_ms` | Milliseconds since logger initialization; -1 means the monotonic clock is unavailable |
| `level`, `event` | Level and event name |
| `result`, `error` | Explicit operation result and error number; a Sony API result is not automatically treated as a POSIX errno |
| `simulated` | Whether the event comes from a controlled self-test |
| `udp_enabled` | Whether the UDP transport was created; does not prove packet delivery |
| `stdout_failures`, `udp_failures` | Counters of previous failed writes; do not yet include the write of the current event |

UDP and stdout logs contain the same bytes. UDP is non-blocking and sends datagrams
shorter than 768 bytes. No connection to the receiver does not hold up the program's
exit. This is a best-effort diagnostic transport; it does not guarantee delivery.

On the Mac each entry in the JSONL file contains `source: host` or `source: ps5` and the reception
time in UTC. A PS5 entry is wrapped in `payload`. Dates in file names are also
in UTC; the console does not need a perfectly synchronized clock.

The host events `capture.ready`, `build.ready`, `transfer.start`, `transfer.connected`,
`transfer.sent`, `transfer.failed`, `capture.summary` make it possible to distinguish an error
connecting to the loader from an observed error in our code. The receiver rejects packets
of another build, from another console address, unknown fields, wrong types and oversized data.
It does not store the raw content of rejected packets. For a given session it accepts one
`run` identifier, detects duplicates, orders the sequence for the summary and reports gaps.

| Summary result | Interpretation |
| --- | --- |
| `success` | Full sequence, working notification, exit 0 and no real ERROR |
| `application_error` | Full sequence with an application error or without confirmation of the notification |
| `partial_app_logs` | Some events arrived; full completion cannot be confirmed |
| `no_app_logs` | No accepted application logs; check the transfer stages, the loader and the UDP channel |

Raw sessions are in `logs/*.jsonl`, summaries in `logs/*.summary.json`,
and the build manifest of a given trial in `logs/*.build.json`. The manifest copy keeps
the ELF checksum, configuration and source fingerprints also after the next version is built.
The folder is local and ignored by Git. `make clean` does not remove it.
`dist/build-info.json` remains a build manifest, not a database of test results.
A new build does not automatically inherit the execution confirmation of an earlier version.

## Local tests

`make test` compiles the actual C logger and `src/main.c` for the Mac. Only
the PS5 notification API call is replaced with a stub in the host test.
The checks cover success and error results, levels, run identifiers, the sequence,
errno preservation, UDP matching stdout, incomplete sequences, packet filtering,
reordering, duplicates and not printing rejected fields containing secrets.
Host tests do not replace receiving real logs from the PS5.

## Rebranding (item 67)

Event `rebrand.stage` (INFO): stage codes of the migration `ps5steam` → `ps5pcgamelauncher` (3 migration, 4 completion,
10–12 runtime, 20/21 numbers of profiles/registries, 30 USB, 90 conflict, 91 rename failed, 92 error after the
rename, 93 skipped files). No paths or names. Table: `docs/REBRAND.md`.

## Game data outside the game folder

Event `game.data` (INFO): codes 1–4 for removing the data of one game (“Delete all” („Usuń grę i dane”): 1 MiB freed, 2 errno, 3 skipped —
game still installed, 4 path refused), 10–15 for the scan “Clear data of uninstalled games…” („Wyczyść dane odinstalowanych gier…”) (number of candidates, MiB, limit,
errno, skipped names, unreadable local registry), 20–23 for the cleanup (games, MiB, failed, kept). No names, AppIDs
or paths. Table: `docs/GAME_DATA_CLEANUP.md` §4.

## Local games

Event `local.scan` (INFO): codes 1–13 for the local games scan (1 scan start with the reason, 2 end with the number of games,
3 root skipped with errno, 4–11 limits and skipped folders as numbers, 12 adding to the library failed, 13 scan
cancelled) and `runtime.stage 861` (local game prepared: 0 `/data`, 1 USB). No folder names, games or paths.
Table: `docs/LOCAL_GAMES.md` §6.

## Interface sounds

Event `ui.sound` (INFO): `result` = code 1–5 (1 port opened, 2 `sceAudioOutInit` failed — information only, 3 the port open
failed, 4 `sceAudioOutOutput` failed, 5 no thread), `error` = 0 or a negative SCE code. Details: [UI_SOUNDS.md](UI_SOUNDS.md) §4.

## Steam game count

Event `catalog.breakdown` (INFO): a series of entries after each successful build of the Steam catalog. `result` = fixed field
code, `error` = a number 0–20 000. Codes:
- 1–6 — PICS types;
- 10–12 — applications only from package 0;
- 20–24 — package `billingtype`;
- 30–33 — licenses skipped and kept with flags;
- 40–42 — game `oslist`;
- 50 — result of variant A;
- 60–67 — variant B classification: source (Steam list / from memory / variant A), result of `Player.GetOwnedGames#1`, list
  size, games kept and moved to “DLC and other” („DLC i inne”), entries outside the catalog, games after classification.

No AppID, PackageID, SteamID or names. Table and interpretation: `docs/research/STEAM_GAME_COUNT.md` §6–7.
