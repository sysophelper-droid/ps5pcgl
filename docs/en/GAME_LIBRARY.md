# Account game list — task 22

[Polska wersja](../GAME_LIBRARY.md)

Status 2026-10-22: **completed and confirmed**, build 8cb9d182008c. Result: a list of the real private library with names,
the game count and DualSense control; synchronisation, missing data and error must
be separate states. The cover, search and sort tasks remain separate.

## Interface plan and review

We keep the TV layout 1920×1080, 120 px margin, Barlow Semi Condensed
Semibold for the title and Barlow Regular for data. Palette: #172638 background, #23374c
surface, #304c65 selection, #7eccef accent, #edf4f8 text, #9cb1c4 descriptions.
Distinguishing feature: a bright vertical bar on the selected row and a much wider name column.

    Library
    Games: N / Account apps: M
    Filter and row range / page
    Name                            Type         Time
    [eight rows OR a state message]
    Refresh / Next / Previous / Filter

(The mock-up shows the English UI texts; the Polish original is in the [Polish version](../GAME_LIBRARY.md).)

The default filter is “Games”; the other groups can still be browsed. The Games counter means
the Game type from the account's own active entitlements, as agreed in task 19.
The total number of applications is not presented as the number of games.
After a refresh we return to Games and the first page.

Plan review: the AppID and the raw Steam type do not help pick a title in an ordinary
list. The AppID stays in the preview; the list shows the Polish type. We use
the recovered space for the name. We add no new decorations and no empty covers.

## States and controls

- Preparation / synchronisation: no final counters and no rows from a partial
  response. The focus can be moved and Circle returns; the page buttons do not work.
- Read completed, zero applications: “The library is empty.”
- Read completed, applications present, zero games: “No games in this library.”; the filter can be changed.
- Read completed, the selected filter has no entries: “No apps in this filter.”
- Error: no empty library and no fake zeros, with the action “Retry download”.
- Data: names, game counter, type and time; up/down selects a row, X opens
  the preview, Circle keeps the position. Pages do not go out of range.
- Refresh is not started repeatedly during an ongoing synchronisation.
  A late response does not take over a focus changed by the user.

Reading stays protected by pairing and account match. An empty result is
published only after the entitlement synchronisation has completed. We do not change the user's profile,
licences or privacy for the purpose of testing an empty account.

## Acceptance

Controller, renderer and protected-HTTPS tests will cover the list, the empty result,
waiting for ownershipCached and error/retry without partial rows.
On the Mac we will review synthetic states. On the PS5 we will check real names and the counter,
paging, focus, an unavailable service and data recovery.
The scope of general error handling and a persistent cache remains in tasks 28–29.

Progress. Report and scope of evidence.


## Visual review on the Mac

Six synthetic views were reviewed: a ready list, synchronisation, an empty
library, no games with other applications present, an empty filter and an error. Texts fit
in the safe area; long names are clipped before the type column.
We show no final counters or partial rows during synchronisation
or an error. Changed names in the hidden cache do not change the pixels of these screens
in the renderer test. The images contain synthetic data only.
