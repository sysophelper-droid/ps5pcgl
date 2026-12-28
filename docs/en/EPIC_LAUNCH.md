# Epic B — launching Epic games through prospero-win

[Polska wersja](../EPIC_LAUNCH.md)

Design: `docs/research/DESIGN_H.md` §3 “Start”, `docs/research/EPIC_RESEARCH.md` §4 (Legendary `get_launch_parameters`).
Implementation: 2026-10-26, night (step 8 / Epic B). Acceptance: `docs/EPIC_LAUNCH_VERIFICATION.md`.

## Flow

`game_launch_prepare` for an identifier with the Epic provider (upper 4 bits) performs the same stages as Steam:

1. runtime (manifest, capabilities), 2. installation (INSTALLED record + `epic-game.bin`),
3. account: a copy of the Epic session (`GameLaunchOps.epic_session`). No session → “Sign in to Epic Games to launch this
   game.” („Zaloguj się do Epic Games, aby uruchomić tę grę.”), unless the catalog says `CanRunOffline=true` (start without the account words, like `legendary --offline`). Publisher's game →
   “unsupported: requires the publisher's launcher” („niewspierane: wymaga launchera wydawcy”).
4. executable: `launch_exe` from the manifest (or the player's choice in “Game profile” („Profil gry”); without `launch_exe` — heuristic over
   .exe files), working directory = the exe's folder (Legendary), PE analysis (architecture, graphics, imports),
5–6. skipped (no SteamStub and no Steamworks layer for Epic builds),
7. prefix from the template (`prefixes/epic-<n>`),
8. presets and `epic-<n>.profile` **without** the account words (offline line); the length of the full line is checked with a placeholder code
   (32 characters), so that no error “burns” the one-time code.

`game_launch_start` (stage 9, right before the start): copy of the session → `GET oauth/exchange` (code valid ~5 min, one-time) →
`epic_launch_prepare` assembles the line:

```
<launch_command> <AdditionalCommandLine> <argumenty profilu?> -AUTH_LOGIN=unused -AUTH_PASSWORD=<kod> -AUTH_TYPE=exchangecode
-epicapp=<appName> -epicenv=Prod [-epicovt="<ścieżka>"] -EpicPortal -epicusername="<nazwa>" -epicuserid=<konto>
-epiclocale=<język> -epicsandboxid=<namespace>
```

(order and limits: `src/epic_launch.h`; 512 B and 31 words — when it does not fit, `-epicusername` is dropped).
`OwnershipToken=true`: `POST ecommerceintegration…/ownershipToken` → file
`prefixes/epic-<n>/drive_c/users/prospero/AppData/Local/Temp/ps5pcgl-<n>.ovt` and `-epicovt="Z:\…"`.
The profile is written again (new SHA-256 hash for `runtime_launch_start`), `profiles.lst` gets
`epic-<n>.profile`, runtime argv `profile=epic-<n>`.

## EOS overlay (2026-10-26)

Games with Epic Online Services (PS5 trial: art of rally) showed a “Missing overlay DLL” window before the start, closed
manually with the mouse. On PC the overlay is installed by the Epic launcher; Legendary/Heroic have `eos-overlay install` for that. We do the
same (`src/epic_overlay.c`, `src/game_launch.c` `epic_overlay_prepare`):

- The overlay is the Epic application `98bc04bc842e4906993fd6d6644ffb8d`, namespace `302e5ede476149b1bc3e4fe6ae45e50e`,
  catalogItem `cc15684f44d849e89e9bf4cec0508b68`, Windows, label Live — like `EOSOverlayApp` in Legendary
  ([legendary/lfs/eos.py](https://github.com/derrod/legendary/blob/master/legendary/lfs/eos.py)). The installation “exists”
  when `EOSOVH-Win64-Shipping.dll` lies in the folder (Legendary `is_overlay_install`).
- We download it with the Epic games engine (`epic_install_assets` → manifest → `epic_install_package`, package 1) with the launcher
  token into `<private directory>/epic-overlay` (0777 — the runtime title reads it). Update check at most once
  a day (`.ps5steam/overlay-check`), like Legendary `check_for_overlay_updates` (24 h).
- Before every start of an Epic game (logged in), preparation stage 7a: installation/update (best effort — an error never
  blocks the start; a failed check leaves the working old version), then in `<prefix>/user.reg` the key
  `[Software\\Epic Games\\EOS]` with the value `"OverlayPath"="Z:/data/.../epic-overlay"` (slashes as in Legendary
  `add_registry_entries` for Wine prefixes; other values of the key remain). A missing overlay removes the value.
  Legendary under Wine sets **only** HKCU `OverlayPath` — not the Vulkan layers (`SOFTWARE\Khronos\Vulkan\ImplicitLayers`),
  because they “do not work in Wine”; neither do we.
- Diagnostics: `runtime.stage 851` (0 ready, 1 old version, 2 missing), `runtime.failed 852` (errno of the registry write).
- **No overlay for chosen games** (app 1.1.11, `eos_overlay_off` in `src/game_launch.c`, by the app name from Epic's
  catalog): Alex Kidd in Miracle World DX. After the exchange-code login Epic required the scope consent, EOS wanted to show it
  in the overlay (its renderer is a separate process — it does not start on the PS5) and crashed (`EOSSDK+0x20b493`). Without
  the overlay EOS may open the consent page in a browser, which runtime `.20` shows as a QR code (`url_open`) — **a trial**: the
  session log's `url summary taken=` line says whether the address came. `runtime.stage 851` = **3**.
  Result of the 1.1.11 trial: without the overlay the same crash, no address (`taken=0`) — EOS crashes handling the reply to the
  exchange code, not because of the overlay. **App 1.1.12** (`eos_portal`): such a game also starts **without Epic's account
  words** — without an exchange code the game's `EpicManager` signs in through Epic's account portal, which without the EOS overlay
  EOS opens in a browser, i.e. as a QR code (sign-in and consent on a phone); `runtime.stage 849` = **4**, the game is not marked offline. Result: the QR code appeared, sign-in and consent on a phone, the game works.
- The 1.1.13 trial (Antstream Arcade without the overlay, `eos_overlay_off`) did not help — the cause was CEF's helper processes, not
  the overlay; the list was removed in 1.1.14, the fix is the CEF rule ([GAME_PROFILES.md](GAME_PROFILES.md) 2e).
- Not done: a row in Settings → Epic account (“Epic overlay: installed / install”) and an option in the Game profile
  (“Epic overlay: Automatic / Disabled”) — automation is enough for the trial; we will add them if the overlay causes harm.
- **Risk (not checked on the PS5):** the overlay may try to start a separate renderer process
  (`EOSOverlayRenderer-Win64-Shipping.exe`), and the PS5 runtime does not create processes (`wineboot c00000bb`). Whether the window disappears
  and whether the game works with the overlay — to be tried on the console.

## Secrets

- The access token does not go into any file; the exchange code is only in the `arguments` line of the prospero-win profile (that is how
  the runtime passes it) — after the session (`game_launch_finish`), on a failed start, on uninstall and at the
  next application start (`game_launch_profiles_cleanup`) the words `-AUTH_PASSWORD=…` and `-epicovt=…` are removed,
  and the `.ovt` file too. Buffers (`EpicSession`, line, code) are cleared; the rendered profile text as well.
- Diagnostics: `runtime.stage 849` (1 = line with the account, 0 = offline), `epic.auth 4/10` (result of the exchange / OVT), stage
  codes `runtime.*` as for Steam — without names, appName, accounts and codes.

## Other changes

- Names in the runtime: the profile's `id`/`prefix`, the `profiles.lst` lines, `profile=` in argv and recognition of the session report
  use `game_id_stem` (`steam-<appid>` unchanged byte for byte, `epic-<n>`); the `profiles.lst` cleanup recognizes
  both prefixes.
- “Game profile” (choice of exe/folder) reads the stored Epic manifest.
- Game details: “Requires Epic Online Services…” („Wymaga Epic Online Services…”) for an installed game with the EOS SDK/bootstrapper
  (“…with Easy Anti-Cheat: may not start” („…z Easy Anti-Cheat: może się nie uruchomić”) for EAC) — flags from `epic_eos_paths_flags` at installation.
- Home tiles only for Steam (URI `epic:` — later).

## The night's decisions (for review)

1. The `-epiclocale` language from the game language preference (`polish` → `pl`, …), default `en`.
2. No network, but with `CanRunOffline` — start without the account words; otherwise refusal before the start.
3. The exchange code is fetched in `game_launch_start` (not in preparation), because Cloud synchronization runs between them.


## Offline start (2026-10-26)

Without an Epic session (offline / not logged in) or when Epic does not issue an exchange code: the game starts with the offline line
(`epic_line`: command from the manifest, catalog and profile arguments), `GameLaunchReport.epic_offline=1`,
`runtime.stage 849` (DIAG_EPIC_ARGS) with result 0 (no session) or 2 (exchange code unavailable). Previously a start without a session
was possible only for games with `CanRunOffline=true`. The ownership token (`-epicovt`) is still required online (refusal = license).

## A program handed over by a launcher (2026-11-16, app 1.1.9)

When the manifest's start file is the game's launcher (e.g. Amnesia: The Dark Descent's `Launcher.exe`) and it starts the real
program (hand-over, Wine 1069 — [GAME_LAUNCH.md](GAME_LAUNCH.md)), the app writes `.ps5steam-handoff-epic` in the prefix
(`<start file>\n<0|1>\n`): which program was handed over and whether the launcher gave it Epic's words (`-AUTH_*`, `-epic*`). It
removes Epic's words from the hand-over's words it stores in the profile (one-time code, account — they never stay in the profile).
At an Epic start, when the start file is that program:

- **without Epic's words** (record `0`): a start without the account words, without an exchange code and without the manifest's
  command/arguments (they are the launcher's) — only the profile's arguments; `runtime.stage 849` with result **3**. Amnesia takes its
  whole command line as a config file path (`Unable to open config file '-AUTH_LOGIN=…'`) — with Epic's words it did not start;
- **with Epic's words** (record `1`): fresh account words as usual, but without the manifest's command/arguments.

Another start file than the handed one (the player's choice in the editor) — Epic's words as always. **App 1.1.10**: the hand-over itself did not work in Epic games before — an Epic start renders the profile again
(`start_epic_profile`) and did not know the prefix path, so the profile got no `PW_HANDOFF`/`PW_HANDOFF_DIR` (the same for the
recipes' DXVK options file); the test now checks these variables in the start's profile. Test:
`tests/test_game_launch.py` `test_epic_launcher_handoff_without_epic_words`.

## Playtime (2026-10-27, item 8 of the night plan)

Details: [PLAYTIME.md](PLAYTIME.md). `game_launch_start`, after the start is accepted, opens a playtime queue entry
(`epic_playtime_begin`: game, appName, the account of the launch session or “any” for an offline start, runtime session UUID).
`game_launch_finish` **before** the log cleanup (the cleanup rewrites the log and changes its modification time) closes
the entry: start = the time from the `PW_REPORT/1` header of the session log (or the start from the journal), end = the time of the last write to
`session-N.log`. No log, failed start (`start-failed`) or a time outside 1 s – 24 h → entry removed (no guessing).
Diagnostics: `runtime.stage 853` (2 closed, 3 without time), `runtime.failed 853` (1000·stage + errno).

## 7. EOS sign-in with the exchange code — R2 analysis (2026-11-15)

**Evidence** (console log, Epic game `epic-359`, UE 4.27, started with `-dx11`): ~34 s after the start the game calls
`CreateProcess "C:\windows\system32\winebrowser.exe" "https://www.epicgames.com/activate?userCode=…"` twice ("process creation
is not supported on PS5"), 60 ms later UE4 crashes (`EXCEPTION_ACCESS_VIOLATION` at 0x10; `EpicAccountId` empty). The device
code came from Epic's servers, so EOS networking and TLS in the game work — EOS did not accept the exchange-code sign-in (or
did not use it) and fell back to the account portal (a device code in a browser). The EOS overlay, which would show that step
on a PC, does not start (`EOSOverlayRenderer-Win64-Shipping.exe` is a second process).

**Compared with Legendary/Heroic** (Legendary `master`, `legendary/core.py` `get_launch_parameters`, `legendary/api/egs.py`
`get_game_token`/`get_ownership_token`, read 2026-11-15; Heroic starts Epic games through `legendary launch`):

| Item | Legendary | The app (before R2) |
| --- | --- | --- |
| Exchange code | `GET account-public-service-prod03…/account/api/oauth/exchange` with the launcher token, right before the start | the same: the launcher client's token `34a02cf8…` (after exchanging the Switch token), `epic_account_exchange` in `game_launch_start`, once a start; preparation uses a placeholder, so it does not consume the code |
| Words and order | `-AUTH_LOGIN=unused -AUTH_PASSWORD=<code> -AUTH_TYPE=exchangecode -epicapp=<appName> -epicenv=Prod [-epicovt=…] -EpicPortal -epicusername=… -epicuserid=… -epiclocale=… -epicsandboxid=<namespace>` | identical (the name in quotes — Windows strips them; the line in UE4's crash report matches) |
| `-epicovt` | only with `OwnershipToken` | the same (`EPIC_GAME_OWNERSHIP_TOKEN`), from 1.5.1 also when Denuvo is detected; up to 1.5.0 a wrong field name was read and no game got the token |
| `-epicdeploymentid` | **added when the game's sidecar (assets/v2 `elements[0].sidecar.config`) has a `deploymentId`** | **missing** — the field existed in `epic_launch.c` but nothing filled it |
| `EOS_LAUNCHED_BY_EPIC` | set by the EOS SDK itself (from `-EpicPortal`) | the same (`SetEnvironmentVariableW` in the log) |

**Fix (R2a):** at a start with the account the app fetches this game's assets/v2 answer (the install's request, the launcher
token) and takes the sidecar's `deploymentId` (`epic_install_deployment_id`; only `[A-Za-z0-9._-]{1,128}`), and `epic_launch`
adds `-epicdeploymentid=<id>` after `-epicsandboxid` (as Legendary). Best effort: no answer or no id does not block the start; a
line too long → the start goes on without the id (checked before the code is made, so the code is not lost). The id never
reaches a log. Diagnostics **`runtime.stage 887`**: 0 passed, 1 the sidecar names none, 2 left out (line too long), +10 with
`-epicovt`; **`runtime.failed 887`** = the fetch's `EPIC_INSTALL_*` code.

**Candidates that cannot be decided without the console** (trial U6 in RUNTIME_20_VERIFICATION.md):

- **C1 — account consent** (most likely): the account had not granted this game's EOS permissions (first start outside the
  EGL); the exchange-code sign-in then ends with a consent request and the game goes to the account portal (on a PC — the EOS
  overlay, here — a browser). With R2b (the address as a QR code, [RUNTIME_20.md §0.2](RUNTIME_20.md)) the player finishes it
  on a phone; the next start should go through with the exchange code, without `url show`.
- **C2 — no `-epicdeploymentid`** (fixed above): a game with several EOS deployments could miss the right one.
- **C3 — code consumed/expired**: a code lives 300 s and is single-use; in this run the game starts once (`cycle=0`) seconds
  after the code is made. Note the launcher hand-off (Wine 1069): the second program gets the same line, so an already used
  code — this concerns games with their own launcher, not this one.
- **C4 — the game's logic**: a game may always try persistent sign-in / the portal first, whatever the arguments.

The 0x10 crash followed the failed browser start; with R2b the game gets "a browser that started" and keeps running.
