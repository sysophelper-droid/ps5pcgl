# Library sorting — task 25

[Polska wersja](../LIBRARY_SORT.md)

## Operation and rules

The library starts in the order **“Name A–Z”** („Nazwa A–Z”). On the selected row press
**right** to move, without changing the game, to the **“Sort”** („Sortuj”) button above the list.
**X** cycles through: “Name Z–A” („Nazwa Z–A”), “Least played” („Czas rosnąco”), “Most played” („Czas malejąco”), Name A–Z.
After a change the application opens the page containing the previously selected game and highlights
its new row. The X preview and returning with Circle still refer to the same AppID.
From the first row, up leads to Search; the three buttons above the list are also
reachable with left/right. Left from a row moves the focus to the Search button.

Names are compared case-insensitively for ASCII, with the same folding of Polish
letters as in search (e.g. Ł/ł → l). Other characters are compared by UTF-8 code
points. This is not full Polish collation nor full Unicode case folding;
digits are compared as text. An empty name goes to the end in both directions.

Time is compared numerically in minutes, also for 0 and UINT32_MAX. A known
**0 min** precedes positive times in ascending order. **No data** always
goes after all known times, also in descending order. For equal
keys and within groups of missing data, ascending AppID applies regardless
of the direction. The choice does not depend on the previous page layout.

Sorting works on the full verified catalogue in memory, before the filter,
search and paging. Changing the filter or the query keeps the order
and returns to the first page of results. A refresh keeps the sort and the query,
and the filter returns to Games as in task 22. Start → Library and the preview keep
the state within the current process. After the application is restarted, Name A–Z returns;
we do not add persistent storage of the order to the settings.

## Implementation

`library_sort.c` builds indices with a stable merge, without recursion,
locale or a qsort import. Since task 30 `library_index.c` prepares on the worker
five orders (also by AppID) before the catalogue is published, outside the UI lock.
The orders, the result index and the mask take at most 500 224 bytes;
the temporary merge buffer is an additional 80 000 bytes. Changing the mode uses
a prepared order, and a page copies eight records without sorting
or new allocations. The main AppID array stays in protocol order.
The query mask is reused when the filter/order changes.
Publication of the visible selection is protected by a mutex. Measurements.

The controller remembers the identity of the selected row before moving to the button.
Changing the page, filter or query must not leave an identity from outside the current
page. No results does not create a phantom selection. Loading, error and no
active session block sorting. Sign-out clears the library data and the order.

The `sort.applied` diagnostics contain only the mode 1–4 and the number of results 0–20000.
They do not record names, AppIDs, the selected game's time or the query contents. Redaction
of the on-screen keyboard key positions stays active.

## Look plan and review

We keep the palette: background #172638, panel #23374c, focus #304c65, accent #7eccef,
text #edf4f8, captions #9cb1c4. Header Barlow SemiCondensed Semibold, data
Barlow Regular. Eight rows, the cover and the four bottom actions stay readable.

Layout: `Biblioteka | Szukaj | Wyczyść | Sortuj: bieżąca kolejność` (Library | Search | Clear | Sort: current order), below it
counters and the page, then the list with the cover, at the bottom the existing actions.
The distinguishing feature is the direct jump of the selected game between pages after sorting.
Before coding, an extra dialog was rejected as unnecessary for four modes;
the search field and the Clear button were narrowed, leaving 430 px for Sort.

Review of synthetic PNGs after implementation: the longest caption “Sort: Most played”
(„Sortuj: Czas malejąco”) fits in the button; the focus is clear, the list keeps eight
rows and column widths, no data is shown after the known times.
Previews are produced by the production C renderer with synthetic data only.

Hardware acceptance and evidence: LIBRARY_SORT_VERIFICATION.md.
