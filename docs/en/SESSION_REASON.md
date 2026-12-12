# Reason of the last session — "Last session: …"

[Polska wersja](../SESSION_REASON.md)

Item P1 of the night of 2026-11-15 (NIGHT_PLAN_2026-11-15.md), lane B1 (app). Verification:
SESSION_REASON_VERIFICATION.md.

## 1. Goal

After a game the app says what **probably** went wrong: besides "Issues" in the compatibility field, the game details show a
line under "Last played", e.g.

- `Last session: MFC80.DLL is missing (Visual C++ 2005)`
- `Last session: steam_api64.dll has the wrong architecture (32/64-bit)`
- `Last session: the game tried to run the installer vcredist_x86.exe`
- `Last session: OpenGL did not start`
- `Last session: crash in xaudio2_7.dll +0xF20D`

A clean session (outcome `clean`) has no line — and clears the previous reason.

## 2. How the app learns that a session ended (as of 1.0.20)

1. `runtime_launch_recover` (`src/runtime_launch.c`, at app start after the return, bridge worker) takes the journal entry
   `<private>/launch/<uuid>.json`, finds the runtime's `session-N.log` (`/data/prospero-win/logs`, the 8 newest, matched by
   `PW_REPORT/1 … profile=<stem> … time=`) and classifies the outcome (`runtime_session_classify`: clean / crash / no-frame / …).
2. `net_launch_recover` (`src/ui_bridge_net.c`) calls `game_launch_finish` (`src/game_launch.c`): last played, compatibility,
   Epic/GOG playtime, launcher hand-off.
3. **New:** `game_launch_finish` → `session_reason_note`: the same log (`RuntimeSessionReport.index`) is read by the reason
   classifier (`session_reason_read_log`) before the Epic log scrub rewrites it; the result goes to `<private>/launch/<stem>.last`
   (`session_reason_store`). No log → the reason of the outcome alone (`no-log`).
4. Game details: `net_profile_read` (bridge worker) adds the `last_*` fields to `UiProfileSummary` (`game_launch_last_session`),
   `model_detail` copies them into `UiGameDetail` (code + name), and the screen (`ui_screens.c`, `last_session_text`) builds the
   text from the i18n catalogue in the active language (`details.last_session.*`).

## 3. Classifier — `src/session_reason.c`

A pure C module (no allocation while classifying, every line ≤ 4096 B, the log read with a 4 MiB cap). Input: the log text, the
session outcome (`RUNTIME_OUTCOME_*`) and whether the game showed a frame. It picks **one** reason, most specific first:

| Code | Token | Seen in the log (`WINE …` = Wine's stderr, `PW_WINE64 …` = the title) |
| --- | --- | --- |
| 2 | `missing-mfc` | `import_dll Library mfc<NN>[u…].dll (…) not found` → Visual C++ release: 42 → 6.0, 70 → .NET 2002, 71 → .NET 2003, 80 → 2005, 90 → 2008, 100 → 2010, 110 → 2012, 120 → 2013, 140 → 2015–2022 (also `mfcm…`, satellites such as `mfc140enu`) |
| 3 | `wrong-arch` | `import_dll Loading library X (…) failed (error c000007b)` or `Bad EXE format for …` |
| 1 | `missing-dll` | the first `import_dll Library X (…) not found` (other than MFC) |
| 4 | `installer` | `CreateProcessInternalW` of an installer: `vcredist*`, `vc_redist*`, `DXSETUP`, `dotnetfx*`, `ndp4*`, `physx*`, `oalinst`, `xnafx*`, `UE*Prereq*`, `msiexec`, `setup*`, `install*`, `*redist*`, `*prereq*`, or a path with `_CommonRedist` / `\Redist\`; not: `unins*`, `winedbg`, crashpad, `wmic` |
| 5 | `opengl` | no frame, the game loads `opengl32.dll` / `libgallium_wgl.dll` (or a `zink provider=` line) and there is an error: `zink provider=` ≠ `ok`, `err:wgl:` (except `internal_context_create`, present in every session), `err:opengl:`, `ZINK: failed`, `MESA: error`, or game text with "OpenGL" and "fail/unable/could not/cannot/not supported" |
| 6 | `crash-at` | the first `wine: Unhandled … at address A` (fallback `PW_WINE64 fault signal=… rip=A`) and the module of the `Loaded L"…" at BASE` lines **before** the crash with the highest base ≤ A, A − BASE < 256 MiB → module + offset |
| 7–12 | `crash`, `no-frame`, `start-failed`, `close-timeout`, `no-log`, `unknown` | the plain outcome when nothing more specific is found |
| 13, 14 | `guard-memory`, `guard-no-frame` | **reserved for M2** (the title's memory guard) — see §5 |

Order: when the game showed a frame and a crash site is known → `crash-at` (a missing plugin DLL is rarely the cause after many
frames); otherwise MFC → wrong architecture → missing DLL → installer → OpenGL → crash site → outcome. Outcome `clean` always
gives `none`.

Names (DLL, module, program) are file names without the path; allowed characters `[A-Za-z0-9 ._+~()-]`, others → `_`, up to
47 bytes.

## 4. Storage and privacy

- File `<private>/launch/<stem>.last` (e.g. `steam-220.last`, `epic-7.last`), 0600, atomic write, text: `ps5pcgl-last/1` +
  lines `code=`, `outcome=`, `at=` (session start), `vc=`, `seconds=`, `offset=`, `name=`. Unknown keys are skipped (room for
  later), a damaged record = no line. The journal upkeep (`runtime_journal_prune`) leaves it alone (only `<uuid>.json`).
- File names from the log can contain the game's name (`Game.exe`), so they **never** reach diagnostics: the event
  `runtime.stage 880` carries the code only (`SESSION_REASON_*`), and for MFC a second event `1000000 + Visual C++ year`.
  `runtime.failed 880` = errno of the write.

## 5. Hook for M2 (integration)

Runtime `.19` (lane A1) closes the game on its own at the critical memory threshold or after N s without a frame and writes the
reason code into a session state file ([RUNTIME_19.md](../RUNTIME_19.md) section 0 — the runtime lane defines the format).
Integration:

1. in `session_reason_note` (`src/game_launch.c`, comment "M2 hook") read the state file of this session;
2. call `session_reason_guard(&why, SESSION_GUARD_MEMORY | SESSION_GUARD_NO_FRAME, seconds)` — a guard close wins over what the
   log says and keeps `outcome` and `at`;
3. the texts exist already: `details.last_session.guard_memory`, `…guard_no_frame` (`{seconds}`), `…guard_no_frame_any` (limit
   unknown).

**Done by the integration** (2026-11-16, [RUNTIME_INTEGRATION_19.md](RUNTIME_INTEGRATION_19.md) section 3): the state file
`/data/prospero-win/state/<stem>.state` (removed before the start) is read by `session_state_read` (`src/session_state.c`);
`reason=memory_*` → 13, `reason=no_frame` → 14 (seconds = the longest gap without a frame), `state=running` → the log decides;
diagnostics `runtime.stage 884`.

## 6. Limits

- The classifier sees only what the log has: `trace:process` and `trace:loaddll` are in the title's default `WINEDEBUG`
  (`err+all,+loaddll,+process`); the player's own channels without them turn off the installer and crash-site detection.
- The crash module is an approximation (base ≤ address, no image size) — an address in JIT code or on the heap gives the nearest
  module below within 256 MiB; further away → a plain "the game crashed".
- The reason is shown in the game details; the session result screen (right after the return) is unchanged.
