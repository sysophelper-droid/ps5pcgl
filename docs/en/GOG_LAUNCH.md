# GOG — launching

[Polska wersja](../GOG_LAUNCH.md)

Status: stage 2 (2026-10-29), **host only**. Design: `docs/research/GOG_DESIGN.md` §4. Code: `src/gog_launch.c`
(installation facts, command line, registry fragment), `src/game_launch.c` (`prepare_gog_locked`), `src/gog_install.c`
(`gog_parse_info`, `gog_install_info_build`).

## Installation facts — `.ps5steam/gog-game.bin`

Text `gog-install/1` with `key=value` lines and a CRC-32 at the end, written atomically. Fields: `id`, `flags`
(`GOG_INFO_SCRIPT` — meta `scriptInterpreter`, `GOG_INFO_TASK` — a task was found, `GOG_INFO_DOSBOX` — launch file in the
dependency package, `GOG_INFO_DEPENDENCIES`), `product`, `build`, `version`, `client` (the game's clientId — for Cloud; **the secret
is not stored**), `language`, `dir` (`installDirectory`), `exe`, `workdir`, `args`, `dlc`.

It is created after the installation is committed, from `goggame-<product>.info` (searched case-insensitively among the package files,
limit 256 KiB). Task selection (`playTasks`):

1. `FileTask` with `isPrimary: true`;
2. the first `FileTask` with `category: "game"` and without `isHidden`;
3. the first `FileTask`;
4. none — `.exe` file heuristic (`pe_select_launch`), like Epic without `launch_exe`.

We skip `URLTask` and `supportTasks`. Paths: `\` → `/`, no `..`, drive letters or absolute paths. The exe gets the
spelling from the manifest (exFAT, letter case), `workingDir` — the spelling of the exe's folder when it names it. `arguments` are kept
only when they are printable ASCII with balanced quotes (< 256 B); otherwise they are skipped (the exe stays).

## Preparation (`prepare_gog_locked`)

| Stage | GOG |
| --- | --- |
| 1 runtime | like Epic |
| 2 installation | INSTALLED record + `gog-game.bin`; missing file → “GOG game installation data is missing. Use the Verify files option.” („Brak danych instalacji gry GOG. Użyj opcji Sprawdź pliki.”) |
| 3 account | **none** — GOG games are DRM-free; launch always without an account and offline |
| 4 exe | `exe` from the facts or the player's choice; working directory = `workdir` (relative to the game folder), without it the exe's folder; PE analysis; import of `Galaxy.dll`/`Galaxy64.dll` → `GameLaunchReport.gog_galaxy = 1` (game details: GOG achievements and online play unavailable) |
| 5–6 | skipped (no SteamStub and no Steamworks layer) |
| 7 prefix | `prefixes/gog-<n>`; runtime registries; for `GOG_INFO_SCRIPT` the GOG fragment (below); the actions of the install script `goggame-<produkt>.script` (since 1.2.8, below) |
| 8 profile | line = the task's `args`, then the player's profile arguments, then the words `build_spec` added (engine rules, the fixes table, a recipe — `engine_args`, as on the Epic line; since 1.2.8) (`gog_launch_line`), unchanged (`\` stays for Wine); > 512 B or > 31 words → “Game arguments are too long for Prospero Win.” („Argumenty gry są za długie dla Prospero Win.”) without launching |

Launch (`game_launch_start`) has no network step; tile/profile `gog-<n>` like Epic. Playtime: the queue entry is opened
at launch and closed with the session log times in `game_launch_finish` (docs/GOG_CLOUD.md “Playtime”).

In 1.4.6, Deus Ex: Invisible War (GOG 1207659068) keeps `-NoIMeanItReally` for the first start. A recorded handoff to `System/Ion Launcher.exe` omits this GOG switch. On return to `System/DX2Main.exe`, the level arguments take the form `Map.gmp?-LoadTravel dummy`. The game rejects the map alone and looks for `dummy.gmp` if the order is reversed. This rule leaves game files unchanged and does not automatically start the next program.

## Registry for games with `scriptInterpreter` (GOG_DESIGN §4.4, step 1)

`gog_registry_fragment` creates `.ps5steam/gog-registry.reg` (Wine registry text, keys relative to HKLM) with sections
`[Software\\GOG.com\\Games\\<produkt>]` and `[Software\\Wow6432Node\\GOG.com\\Games\\<produkt>]` and values `buildId`, `exe`,
`gameID`, `gameName`, `lang_code`, `language`, `launchCommand`, `path`, `productID`, `ver`, `workingDir` (paths
`Z:\…`, Wine escaping). `runtime_prefix_registry(prefix, plik, "gog<n>")` merges it once into `system.reg` (SHA-256 in
`.ps5steam-reg-gog<n>`; a build change = new content = merged again). ASCII only; otherwise we skip it (the launch continues).
The keys' time stamp (`[…] <time>`) is the install record's last change (`updated_utc`: install, update, verification,
move), never the launch clock; the script's keys carry a constant stamp. The same install thus gives the same fragment and
the same hash — a later launch does not merge it (855 = 9); only a real change merges: language, exe, path, DLC, script or
a new version of the install (O9, `research/PEERS_2026-12-12.md`).
Diagnostics: `runtime.stage 855` = 8 + (0 merged / 1 already present / 2 error), error with errno in `runtime.failed 855`.
**UNVERIFIED**: value names (trial G5 on a game with ISI). Step 2 (“Prepare game” with ISI) — out of scope.

## Install script (`gog_script.c`, since 1.2.8)

On Windows GOG Galaxy runs the “install” actions of `goggame-<produkt>.script` (beside `.info`), and many games need what
they leave: Call of Juarez ends itself without `HKLM\Software\Techland\CallOfJuarez` (`SerialNumber`, `DestinationDir`,
`WriteDir`), Bound in Blood reads garbage without `WriteDir`, Gunslinger fails in `std::filesystem` without the folder
`{localappdata}/Techland/COJGunslinger/out/save`. At **every** GOG start (the prefix may be new), also without the
`scriptInterpreter` flag, `gog_script_load` reads the script of the base product and of installed DLC (up to 8, no links,
up to 256 KiB each) and carries out — running nothing:

| Action | What we do |
| --- | --- |
| `setRegistry` HKLM | values `string` (default), `expandString`, `dword` (a number or decimal / `0x` text); the key alone without `valueName`; `Software\…` keys in both registry views (also `Software\Wow6432Node\…`, like the 32-bit interpreter); appended to the fragment `gog-registry.reg` merged into `system.reg` |
| `setRegistry` HKCU | `runtime_prefix_reg_set(prefix, "user.reg", …)` |
| `supportData` (folder, no `source`) | a folder under `{app}` or a user folder of the prefix; existing names matched ignoring case, never through links |

Placeholders: `{app}` (the game folder, in the registry as `Z:\…`), `{userdocs}`/`{documents}`, `{localappdata}`,
`{localappdatalow}`, `{userappdata}`/`{appdata}`, `{savedgames}`, `{userprofile}`, `{commonappdata}`/`{allusersappdata}`.
Skipped (counter `skipped`): other placeholders, files copied from `{supportDir}` (we do not download them), other value
types, `System\…` keys, keys and names outside printable ASCII, a malformed script JSON. Values outside ASCII go as
`\xXXXX`. Actions whose `languages` list has neither `*`, `Neutral` nor the installed language are not taken.
`deleteSubkeys` does not delete subkeys (the values overwrite what is there). `Execute`, `savePath` and shortcuts are not
run (counter `unsupported`). One value of a name per key — the later action wins. Limits: 1024 actions, 256 registry
entries, 32 folders, 16 levels, 128 KiB of fragment. Values (e.g. product keys) never reach logs or diagnostics.

Diagnostics: `runtime.stage 870` = registry values (HKLM + HKCU, < 1000) + 1000 × folders made; `runtime.failed 870`
= errno (< 1000) or 1000 + actions skipped. Wine patch 1024 (`ps5_make_parent`, Gunslinger's missing `Techland`) stays as a
safety net for games outside GOG.

## Host tests

- `tests/test_game_launch.py` `test_gog_launch_task_working_dir_arguments_registry_and_no_account`: full preparation and
  launch without any account hooks, dependency exe, working directory, arguments with `\` and quotes, fragment in `system.reg`,
  stamp, Galaxy flag, word limit, missing `gog-game.bin`.
- `tests/test_game_launch.py` `test_gog_registry_merge_skipped_when_only_the_clock_changes` (O9): the first launch merges (8),
  launches at another time skip (9, `system.reg` and the fragment unchanged), a change of language, exe or `updated_utc` merges again.
- `tests/test_game_launch.py` `test_gog_install_script_keys_folders_and_user_values`: HKLM keys in both views, the
  `supportData` folder, an HKCU value and code 870 without the `scriptInterpreter` flag; `test_fixes_table_keyed_by_gog_product_and_epic_app_name`:
  the table's words on the GOG line.
- `tests/test_gog_script.py`: script actions under ASan/UBSan (Call of Juarez, Gunslinger, languages, types, placeholders,
  escaping, HKCU, skipped, limits, `gog_script_load`/`apply` on real folders).
- `tests/test_gog_launch.py`: facts file (reading, CRC, rejections), `gog_launch_line`, exact fragment text, language
  mapping, task rules 1–3, merged depot model, facts from an installed folder.

## PS5 trials

| Trial | Criterion |
| --- | --- |
| **G5** (launch part) | the game starts from `playTasks`; for a game with `scriptInterpreter` the GOG entries are visible in the prefix's `system.reg` |
| **G6** (DOSBox/ScummVM) | launch through the DOSBox task; result in `docs/GAME_COMPATIBILITY.md` |
| **G11** install script | Call of Juarez, Bound in Blood and Gunslinger (GOG) start; `Techland` keys in `system.reg`, Gunslinger's `out/save` folder in the prefix |
| **G10** Galaxy SDK | a game with `Galaxy64.dll` starts offline; details show the Galaxy notice; result in `GAME_COMPATIBILITY.md` |
