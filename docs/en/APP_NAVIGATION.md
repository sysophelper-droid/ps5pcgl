# Screens and navigation — task 20

[Polska wersja](../APP_NAVIGATION.md)

Status 2026-10-22: **complete and confirmed on the PS5**, build a101d60af21b. Start, connection, account, the existing catalog
and a basic preview of a real entry were connected. Tasks 21–31 still have separate
criteria; we do not tick off the full library, covers or the details from task 26.

## Interface direction

An application for the PS5 owner, operated from the couch with a DualSense. Start has
six clear actions: “Library”, “Help”, “Steam account”, “Connection”, “Settings”,
“Exit”. Each screen shows its position in the flow. The distinguishing feature is
consistent selection: an outline around actions and a bright vertical bar on the selected row.

Colors: background #172638, surface #23374c, active surface #304c65,
focus #7eccef, text #edf4f8, secondary text #9cb1c4. We keep Barlow Semi
Condensed Semibold for headings and Barlow Regular for body text and data.
Safe area: 120 px on the sides, 1920×1080. The current fonts and backend are
verified on the console; the structural change is meant to make operation easier, without replacing the style.

    Start → Connection → Steam account → Library → App preview
              ↓                           ↑             │
          Diagnostics                     └── circle ───┘

(Diagram: Connection ↓ Diagnostics; Circle returns from the app preview to the Library.)

Design review before implementation: we keep a simple TV layout
and limit technical buttons on regular screens. Real names and playtime
stay in memory; previews on the Mac use only synthetic data.

## Behavior

- X opens the selected screen/row or performs the described action.
- Circle returns to the previous screen and its selection. On Start it opens
  the exit confirmation; “Stay” is always the first choice.
- Directions and the stick keep the existing repeat and the protection against
  a button held while the pad is reconnected.
- The Library keeps the filter and page during the preview and when returning to the menu.
  Returning from the preview does not fetch data again.
- Library rows are chosen with up/down; the buttons below the list form a 2×2 grid.
  The preview shows the name, AppID, type and received playtime, without pretending to launch.
- Start checks the saved session in the background. It does not start QR or pairing by itself.
  Entering the library without access leads to the connection or the account.
- Leaving a QR attempt still cancels it; opening the logout confirmation
  does not change it. Cancelling the confirmation keeps the previous screen and focus.
- Details are cleared after the session is lost or a catalog read is invalidated.
  The start settings remain consistent with the existing range 0–4: they change
  the starting selection; their labels correspond to the new menu.

## Operation and scope limits

On the Start screen open the Library directly or through “Steam account”. With a
valid saved session no new QR code is needed. “Connection” offers
an access check, pairing, a shortcut to the account and a separate network diagnostics screen.
“Settings” contain the choice of the start tile, save, load and storage diagnostics.
The interrupted-save test remains only in diagnostics.

The Library still shows the catalog of owned applications, including DLC and tools.
The “Games” filter means the Game type according to PICS. The basic preview has the name, AppID,
type and playtime of the selected row. Covers, full details and the presentation
of playtime after sorting remain in tasks 23, 26–27. Handling of all states of
an empty library, errors and the cache has separate acceptance in 22, 28–29.

The history has at most eight frames. Re-entering a screen that is an ancestor
shortens the history instead of creating a cycle. In the legacy mode opening with a full history
is ignored; in UI 2.0 the oldest frame is removed (Options, windows and screens
that open by themselves always open; ○ from the bottom of the history leads to Start). Each screen remembers its own focus; both
confirmations always start on “Stay”. A late account or catalog read
does not move the focus after the user has moved it manually.

Diagnostics `navigation.focus` records only the view number (`result`) and the selection
index (`error`); the latter is not an error code. It does not record names,
AppIDs or the preview contents. Loss of access recognized by the network layer
clears the preview and leads to the account. We do not claim immediate detection of
session changes on the server while the account screen is closed.

## Visual review

On the Mac synthetic images were checked of Start, the Library with an active row,
the Preview, Connection, Settings and the active Steam account. Text fits
within the safe area, Polish glyphs are readable, and the selection distinguishes a row
from buttons. The active account text describes access to the library. The previews
contain no user account data; readability on the TV is confirmed by the user.

Progress. Hardware report and acceptance limits.

Since task 21, approving a new QR attempt automatically opens the Library.
Returning to the account does not repeat the transition. [QR operation](INTEGRATED_QR.md).

Since task 22 the Library starts on “Games”. A refresh returns to Games/page 1;
synchronization, an empty library, an empty filter and an error have separate messages.
[Game list](GAME_LIBRARY.md).

## UI 2.0 (WP-J1, 2026-10-25)

Since wave 2 navigation has two control models in one state machine (`Navigation.ui2`):

- **legacy** (default after `nav_init`, described above) — Start 2×3, library list of 8 rows, only ✕ and ○;
  it remains as a fallback mode when the UI 2.0 resources cannot be created (out of memory), and for the old tests;
- **UI 2.0** (`nav_set_ui2`, enabled by `video_ps5.c`) — the full DualSense button map
  (△ □ L1 R1 L2 R2 L3 R3 Options Create touchpad), Start with a carousel and 4 tiles (“Library”, “Downloads”,
  “Steam account”, “Settings”), a library grid of up to 20 000 entries, lists (Details, the □ menu, the Options menu,
  the install window, Downloads) and confirmations.

New views (numbers are only appended, the `navigation.focus` diagnostics accept a view < 32 and focus ≤ 4095):
12 Menu (Options), 13 Options (□ menu), 14 Installation, 15 Downloads, 16 Confirmation. Start focus:
tiles 0–3, carousel 16 + index. Options opens the main menu from every view except the keyboard and
dialogs; ○ closes the overlay and restores the focus of the view beneath it.

WP-J2 (2026-10-25) added views 17 Control profile, 18 Key selection (11 × 6 grid, no wrapping),
19 Steam Cloud (decision), 20 Launching. In UI 2.0 all screens are drawn with the draw list
(Steam account with the QR code, Logout and Quit as windows over the previous screen, Connection,
network/storage diagnostics, Settings as a list of 5 rows, Help with a button legend, the keyboard);
`renderer.c` remains only for the legacy mode. On lists ← → changes the row's value (Settings,
Control profile), with repeat when held.
Details, button map, screens and diagnostics: [UI_2.md](UI_2.md), verification: UI_2_VERIFICATION.md.

### Top bar and Help (B2, B4 — 2026-10-29)

The top right corner shows the Steam and Epic Games accounts separately: the platform logo, a colored dot and a short state (“Online”,
“Offline”, “Connecting…”, “Signing out…”, “Error”, “Signed out”). A platform that is logged out and has no games in the library (never
used here) is hidden, unless none would remain. Help ends with the row “In game”: holding Options + Create
(about 1 s) closes the game and returns to the application; the same hint is on the launch screen while the game is starting.
Details and the decision about hiding: [UI_2.md](UI_2.md) (“Account status in the top bar, game exit shortcut” — „Status kont w pasku górnym, skrót wyjścia z gry”).

## App language (i18n, 2026-11-02)

Settings → **"Język aplikacji / App language"** (the last row; the label is bilingual so a person who does not read the
current language can find it): **System (…)** / **Polski** / **English** (intent `UI_INTENT_PREF_APP_LANGUAGE`; Cross and
← → change the value). The whole screen changes from the next frame, without a restart; the choice is saved in `ui-lang.txt`
and does not change the "Game language" settings. Every UI 2.0 screen, the UI 1.0 fallback renderer, the GOG LAN page and
the console payload notifications are translated. Details, evidence (39 English golden views) and PS5 trials:
[I18N.md](I18N.md) sections 9–11.
