# Game details — task 26

[Polska wersja](../GAME_DETAILS.md)

Status: completed on PS5, build f9cbb455c957. Acceptance.

## Scope and look plan

The screen shows the data of the selected AppID from a completed, authenticated synchronisation:
the full name, cover, AppID, category, original Steam type, available play time,
the entitlement source and the synchronisation date. The source is **the account's own active Steam packages**:
the service reads its own packages excluding family sharing and confirms their
AppIDs. It does not distinguish a purchase, key, gift or acquisition channel; it does not attribute
the account's total number of packages to a single game. Store metadata that the
current adapter does not fetch is neither added nor guessed.

Palette: background #172638, panel #23374c, focus #304c65, accent #7eccef, text #edf4f8,
captions #9cb1c4. Header Barlow SemiCondensed Semibold; name and data Barlow.
Layout: `header / cover on the left | full name and metadata on the right / back`.
The distinguishing feature is a large cover spine and consistent preservation of the selected game's identity.

Review before implementation: the previous preview had a single shortened name line,
without a cover. Instead of yet another tile grid we choose one readable panel,
full wrapping of the name and five data rows. A missing image gets the same placeholder
graphic as the library. One back button, operated with X or Circle.

## Invariants

- The copy of the details data is bound to the AppID and the account that opened the screen.
- The cover is requested also while staying in the details; a delayed image of
  another game is never drawn as the current game's cover.
- A missing name, type or time is marked explicitly. A known 0 min stays zero.
- Going back does not change the filter, query, order, page or the selected row.
- Disconnecting the pad keeps the screen and data. Loss of the session or an account change removes the
  details copy and closes the screen. We do not introduce a new persistent cache.
- Diagnostics do not record names, the selected game's AppID, the account or play time.

## Implementation and review

The name is wrapped by the real width of Barlow glyphs, up to
seven lines, within the full contract limit of 256 bytes. There is no list ellipsis.
Unsupported glyphs get a visible `?`, consistently with the other UI metadata.
A synthetic preview of 256 letters W takes six lines; all fields fit
above the back button. The short-name preview keeps the spacing and the large cover.
Images ready/missing/in progress/old AppID and the disconnected-pad overlay were checked.

The date is presented in UTC, which is marked next to the time. The conversion works
without the system time zone and without new time-function imports. The range matches
the contract (1970–9999); an unknown date has an explicit message. The entitlement source is
set only after opening data from the completed catalogue of the account itself.
An account change, session loss or loss of the completed catalogue removes the data copy.

Screenshots of the private library are not needed for acceptance and are not saved.
Synthetic trials and hardware confirmations are described in the
acceptance report.
