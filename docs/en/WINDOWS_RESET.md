# "Reset Windows…" — a new game prefix that keeps the saves

[Polska wersja](../WINDOWS_RESET.md)

Item P3 of the night of 2026-11-15 (NIGHT_PLAN_2026-11-15.md), lane B1 (app). Verification:
WINDOWS_RESET_VERIFICATION.md.

## 1. Goal

A game's Wine prefix (`/data/prospero-win/prefixes/<stem>`) goes bad over time: a wrong DLL in `system32`, a damaged registry,
installer leftovers. Until now the only ways out were "Remove game and data" (the saves go too) or deleting over FTP.
"Reset Windows…" makes a new prefix and keeps what belongs to the player.

## 2. Where and how

Game details → □ **Manage…** → **Reset Windows…** (Steam/Epic/GOG and local games; the row exists only when the build has the
operation — `ops.windows_reset`). Question: "Reset the game's Windows?" — "No" / "Reset Windows". Then a toast:

- "The game's Windows will be rebuilt at the next launch" — prepared;
- "This game has no Windows prefix yet — nothing to reset" — the game never ran (or a reset already waits);
- "Could not reset the game's Windows" — an error (e.g. no `/data` grant).

## 3. What stays, what goes

| Stays | How |
| --- | --- |
| `drive_c/users/<user>/AppData`, `Documents`, `Saved Games` (every user, `Public` too) | the old folder **replaces** the new one as a whole (saves, game settings, Steam emulation saves `GSE Saves`) |
| `drive_c/Program Files`, `drive_c/Program Files (x86)`, `drive_c/ProgramData` | **fill**: what the new prefix lacks comes over from the old one (e.g. PhysX, programs from the game's installers); files the new prefix has (Wine's files) win |
| game folder (game data), game profile and app settings (`<private>/…`), prospero-win `.profile`, Cloud state | outside the prefix — untouched |

Goes: the registry (`system.reg`, `user.reg`, `userdef.reg`), `drive_c/windows`, `dosdevices`, the other user folders (Desktop,
Downloads…), the `.ps5steam-*` stamps (the runtime package registry, computer name, Steam client, `installscript.vdf` are written
again at the next start as for a new game).

## 4. How it works — `src/prefix_reset.c`

Two steps, each safe to interrupt and to repeat:

1. **Begin** (`prefix_reset_begin`, bridge worker → `game_launch_reset_windows` under the launch lock — never while this game is
   being prepared): `<prefix>` → `<prefix>.reset-old` (`rename`, seconds, nothing is copied or deleted). The game has no prefix
   now.
2. **Finish** (launch stage 7, right after `runtime_prefix_prepare` made the new prefix from the runtime template;
   `prefix_reset_finish`): the folders of §3 move over (`rename` within `/data/prospero-win/prefixes`), then the rest of the old
   tree is removed. New-prefix paths the old ones replace go to `<prefix>.reset-old/.reset-trash` and leave with it.

Safety:

- the old tree is removed **only** when everything of §3 moved; otherwise the launch fails with the prefix error ("Could not
  prepare the Windows environment for this game.") and the player's data waits in `.reset-old` for the next try (the game
  never starts with an empty prefix);
- when everything moved and only removing the rest failed (e.g. the 2 000 000-entry cap), the game starts and the next launch
  removes the rest (`runtime.stage 881 3`);
- a second reset with an unfinished first one finishes the first; a prefix without `drive_c` (an interrupted template copy)
  while a reset waits goes into the old tree's trash;
- prefix path: absolute, at least two components, no `.`/`..`/empty components; the old tree is always `<prefix>.reset-old` and
  must be a real directory (lstat + the opened descriptor compared); links are moved or removed as links, never followed;
  depth ≤ 48, merge ≤ 16 levels, ≤ 64 users;
- "Remove game and data" also removes a waiting `<prefix>.reset-old` (`prefix_reset_discard` in `game_launch` → `purge`);
  "Clean data of uninstalled games" skips such names (they are not game stems).

Space: until the finish, the old prefix and the new template copy are both on disk (`runtime_prefix_prepare` checks the space as
for a new game).

## 5. M1 (thin prefix) — hook for the integration

Night decision: M1 only for new games **and after "Reset Windows"**. The runtime lane (A4) adds the shared layer; before
`runtime_prefix_prepare` the integration asks `prefix_reset_pending(<prefix>)` — 1 means the new prefix is made after a reset
and may be thin. `prefix_reset_finish` works the same for a thick and a thin prefix (it moves only the folders of §3).

## 6. Diagnostics

`runtime.stage 881`: 1 reset begun, 2 finished, 3 finished but the rest of the old tree waits, 4 nothing to reset.
`runtime.failed 881`: errno. No names, no paths.

## 7. Limits

- Programs from the game's installers come back as files, but their registry keys (e.g. `HKLM\Software\…`) do not — the
  registry is new. Games that need them recreate them or get them from `installscript.vdf` (Steam) at the start.
- When the new template has another user name than the old one, the old user's folders come over under the old name.
