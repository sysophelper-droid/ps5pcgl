# Playtime presentation — task 27

[Polska wersja](../PLAYTIME_DISPLAY.md)

Status: completed on PS5, build d122fd0643a2. Acceptance.

“Total time” („Czas łącznie”) means the total time of a single application returned by Steam,
in minutes, via the same read of our own CM session as in task 15. It is not the
library total, the last session's time, or the time from the last two weeks.

| Steam data | List and details |
| --- | --- |
| No record/field (null) | “No data” |
| 0 minutes present | 0 min |
| 1–59 minutes | e.g. 29 min |
| At least 60 minutes | e.g. 1 h 05 min, 24 h 00 min |

Both screens use a single formatter, `playtime_display_format`. Full hours and the
remaining minutes are shown, without rounding, conversion to fractional hours
or wrapping after 24 hours. The whole uint32 range fits in the field and the column:
4294967295 min → 71582788 h 15 min. We do not add up the time of the base game and DLC.
Missing data is not evidence of zero. A playtime read error keeps the metadata and explicit
gaps, in line with task 15.

Sorting stays numeric by raw minutes. Missing data stays at the
end in both directions, and a known 0 is a valid number. Entering the details
copies the presence field and minutes of the selected AppID; reordering or going back
does not recompute the time or assign a neighboring game's time.

The palette, the Barlow typeface and the layout of tasks 22–26 are kept. What changes is the caption
of the column and the field, and the shorter form of minutes below one hour. The review of the synthetic
PNG shows 0, 9, 29, 59, 60, 125, UINT32_MAX and missing data side by side.
The longest result fits without an ellipsis; the details show the same notation.

For comparison with official Steam, use the same account and the total time,
taking into account the hour rounding of the official view. Example: 1 h 49 min
may be presented as about 1.8 h. We do not request public game details,
a Web API key, or copy private titles/times into the logs.

[Read and data source](STEAM_PLAYTIME.md),
task 15 acceptance,
presentation acceptance.
