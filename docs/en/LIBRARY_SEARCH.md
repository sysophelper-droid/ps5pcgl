# Searching with the pad — task 24

[Polska wersja](../LIBRARY_SEARCH.md)

Status: completed on PS5, build 7fd40441ab52. Report.

## Interface design

The user sits in front of a TV and searches for a game with the DualSense alone.
We keep the frontend-design design: background #172638, panel #23374c,
focus #304c65, accent #7eccef, text #edf4f8, secondary text #9cb1c4.
Barlow SemiCondensed Semibold: screen title; Barlow Regular: text and keys.

Two buttons above the list: “Search” („Szukaj”) with the current query and “Clear” („Wyczyść”).
The keyboard takes a separate screen: the query, five rows of ten characters,
and below them “Space / Backspace / Clear / Search / Cancel” („Spacja / Usuń znak / Wyczyść / Szukaj / Anuluj”).
Distinguishing feature: visible Polish letters and search matching text written without diacritics. Assessment before building:
the native screen shares the margins, focus and navigation of the library; large keys
stay readable on a TV. We do not change the eight rows or the paging buttons.

## Behaviour contract

- Own keyboard, drawn on the PS5, controlled with the D-pad/left stick and X.
- Circle or Cancel discards the draft changes and keeps the query, page and list.
- Search applies a substring of the name: case-insensitive for ASCII A–Z and Polish diacritics.
  This is not full Unicode case folding. Other characters are compared literally.
- Query: max. 64 characters / 128 bytes of UTF-8; outer spaces are trimmed.
  Deleting removes the whole last UTF-8 character. The field contains no tokens or SteamID.
- Searching works on the full, verified catalogue in RAM and combines with the type
  filter; not only on the current page. Applying and clearing return to
  the first page and the first result; no results directs the focus to Clear.
- No results is a separate state, with Search/Clear available.
- The preview, returning via Start and pages keep the applied query.
- A refresh keeps the query, restoring the default Games filter and page 1.
- Draft and applied queries do not reach the service, settings or logs;
  sign-out and loss of the active session clear them. We do not save the query to disk.

## Preview assessment

The keyboard and the empty result with focus on Clear were reviewed. The TV
safe margins, large key letters and a clear confirmation were kept. The field of a
long query shows its end with the cursor; the character counter and the limit
message stay visible. The data in the previews is synthetic.

A C/HTTPS test under ASan/UBSan confirmed editing through the production controller,
the full catalogue, no results/clearing, pages, filter, refresh, cancelling
and sign-out. Unit tests cover Polish letters, substrings, limits,
UTF-8 and reachability of all 55 keys. Hardware acceptance is described in the report.

Diagnostics omit the editor's key positions: the keyboard focus is redacted
to zero and emits no key changes. The search.applied event contains only
the number of results and characters. Normalisation has its own bounded buffer shift,
without adding a new memmove import to the native runtime.
