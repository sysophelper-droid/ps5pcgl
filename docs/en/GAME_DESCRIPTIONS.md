# Game descriptions (all platforms)

[Wersja polska](../GAME_DESCRIPTIONS.md)

Status: short description — **implemented on the host 2026-10-29**, PS5 trial L19 (LOCAL_GAMES_VERIFICATION.md).
Full description in the “Description” („Opis”) tab, Epic and GOG — **implemented on the host 2026-10-30** (user's decision 2026-10-30), awaiting PS5
trials (section 8).

## 1. Goal

The game details have two tabs switched with L1/R1: “Info” („Informacje”; game facts, the menu and a short description under the facts)
and “Description” („Opis”; the whole description in a scrolling field). Descriptions exist for Steam, local games with a matched AppID, Epic
Games and GOG. No description shows “No description” („Brak opisu”), a network failure shows “Could not load the description” („Nie udało się wczytać opisu”) with a retry — never an
endless loading state nor text pretending to be a description.

## 2. Sources

| Platform | Short description | Full description |
| --- | --- | --- |
| Steam | `https://store.steampowered.com/api/appdetails?appids=<id>&filters=basic&l=polish`, field `short_description` | the same request: `about_the_game`, empty → `detailed_description` |
| Local | the same for the game's AppID (`steam_appid.txt`, automatic match or the player's pick); no AppID → “No description” | as Steam |
| Epic Games | catalog (`epic_library.c`, the `bulk/items` request already returns it): `description`; equal to the title → dropped | `longDescription`; equal to the short one → dropped |
| GOG | `https://api.gog.com/products/<id>?expand=description&locale=pl-PL`: `description.lead` | `description.full` |

- One request gives both texts. Steam: a Polish answer with neither text → `l=english`; GOG: `pl-PL` → `en-US`. No sign-in, no
  account tokens (GOG: only the `User-Agent` header; the host `api.gog.com` was already used by the library — the code has no
  host allowlist, every host gets pinned TLS verification in `steam_transport.c`).
- Epic: no network — the `description` hook (`provider_epic.c`) reads `epic-games.bin` (id → namespace/catalogItemId) and
  `epic-catalog.bin` of the last sync. The catalog cache format 2 (`PS5ECAT2`) adds two texts per record; a format 1 file
  (`PS5ECAT1`) is refused like `gog-catalog.bin` version 1 — the next sync fetches the Epic catalog again (once, about 70
  requests for 567 items). Until then an Epic description is a transient error (retried). UNVERIFIED on live data: which catalog
  items carry `longDescription` (absent → the tab shows the short text).
- GOG: the `description` hook (`provider_gog.c`) takes the product id from the artwork table (`GogArt.product`, filled by a sync
  and at start from `gog-catalog.bin`); a game outside the library → “No description”, library not known yet → transient error.
- A platform giving only the full text: short = the start of the full one (lines joined, "…"); only the short one: the “Description” tab
  shows it.

Interface (`provider.h`): `int (*description)(uint32_t id, atomic_int *cancelled, char *out, size_t capacity, char *full, size_t
full_capacity)` — blocking, instance-free (“Game data” thread), 0 (at least one text) / `STEAM_IO_NOT_FOUND` (none: cached) / other
`STEAM_IO_*` (transient). When the hook is `NULL` and `steam_appid` exists, `game_meta.c` fetches the Steam texts of that AppID itself.

### Language of the descriptions (2026-11-02, version 1.0.3)

The descriptions are in the **app language** (“App language”), with English as the fallback:

| App language | Steam (`l=`) | GOG (`locale=`) | Epic (catalog, `locale=`) |
| --- | --- | --- | --- |
| Polski | `polish`, when it has no text → `english` | `pl-PL` → `en-US` | `pl-PL` |
| English and any other | `english` only | `en-US` only | `en-US` |

- The descriptions thread reads the language through `i18n_builtin_language()` (safe from any thread) at every request.
- The language is part of the cache key (`descriptions.bin`, `descriptions-full.bin`): bit 29 of the source field for English (a Steam
  AppID is < 2^28; bit 28 of version 1.0.3 — with Polish Epic texts under the English key — no longer matches). Entries written before (in Polish) stay valid for Polish; after a language switch a game's description is fetched
  again. The file format is unchanged. One entry per game — going back to the previous language fetches the description again.
- Epic (1.0.4): the texts come from the catalog saved at the sync. `epic-catalog.bin` in format 3 records the language of the
  answers (format 2 = `pl-PL`); a sync reuses the stored items only in the same language, otherwise it fetches the catalog again
  (about 70 requests for 567 items, once per language switch). The Epic account thread compares the catalog's language with the
  app's every 30 s and on a difference **starts a sync by itself** (once per language). Until it ends an Epic description is in a
  transient error state (retried), never with a text in another language. Version 1.0.3 did not do this: the sync kept the Polish
  items and the descriptions cache stored them under the English key (“still in Polish or not at all”).
- Tests: `test_steam_store` (English: `l=english` only), `test_gog_library` (`en-US` only), `test_local_meta`
  (Polish → English → Polish: three requests `polish`, `english`, `polish`, the right texts).

## 3. Text (HTML → plain text)

Shared converter `html_text.c` (`html_text_convert`), pure (no allocation, no IO), for Steam, GOG and Epic:

- tags removed; `<script>`, `<style>`, `<noscript>`, `<template>`, `<svg>`, `<video>`, `<audio>`, `<object>`, `<iframe>`,
  `<head>`, `<title>` and comments — with their content; images leave nothing;
- multi-line mode (full description): `<br>` — a new line (two in a row — an empty line), `<p>`, `<h1>`–`<h6>`, `<ul>`, `<ol>`,
  `<table>`, `<hr>`, `<blockquote>`… — a paragraph (empty line), `<div>`, `<tr>` — a new line, `<li>` — a new line and "– " (the
  UI font has no "•", so U+2022 and similar become "–" as well), `<td>` — a space; single-line mode (GOG/Epic short text) — every
  break is a space;
- entities `&amp; &lt; &gt; &quot; &apos; &nbsp; &#N; &#xH;` and typographic ones (`&ndash; &mdash; &hellip; &bdquo; &rdquo;`…);
  unknown ones stay text; never a control character or a surrogate; `&shy;` and zero-width characters dropped;
- invalid UTF-8 → `?`, control characters dropped, white space collapsed, at most one empty line, no spaces at line ends;
- longer text: cut on a character boundary with "…" (`*truncated`);
- safe on truncated/hostile input: every scan bounded by the size and the first NUL, no recursion; an unterminated
  tag/comment/quote ends the text.

The Steam short description still goes through `steam_store_text_clean` (unchanged; ≤ 1023 B).

## 4. Limits and memory

| Limit | Value | Where |
| --- | --- | --- |
| Short description | ≤ 1023 B + NUL (`STEAM_STORE_DESCRIPTION_MAX`, `HTML_TEXT_SHORT_MAX`, `EPIC_DESC_SHORT_MAX`) | all |
| Full description after conversion | ≤ 16 383 B + NUL (`HTML_TEXT_FULL_MAX` = `GAME_META_FULL_MAX` = `UI_DESC_FULL_BYTES`), cut with "…" | all |
| Steam `appdetails` answer | ≤ 2 MiB (`STEAM_STORE_DETAILS_LIMIT`) | `steam_store.c` |
| GOG `products/<id>` answer | ≤ 1 MiB (`GOG_DESCRIPTION_JSON_MAX`) | `gog_library.c` |
| Epic catalog page | ≤ 4 MiB (`EPIC_JSON_MAX`, unchanged) | `epic_library.c` |
| Epic texts in the library's memory | arena ≤ 4 MiB (`EPIC_DESC_ARENA_MAX`); once full only the short text, then none | `epic_library.c` |
| `epic-catalog.bin` | ≤ 12 MiB (`EPIC_CATALOG_FILE_MAX`, was 8 MiB); saving allocates the exact size | `epic_library.c` |
| Short description cache | ≤ 256 entries (`descriptions.bin`, format unchanged) | `game_meta.c` |
| Full description cache | ≤ 64 entries (`GAME_META_FULL_ENTRIES`) and ≤ `memory_share(256 KiB, 1, 256, 2 MiB)` text bytes (256 KiB with the 64 MiB budget, 2 MiB from 512 MiB); LRU | `game_meta.c` |
| Lines of the “Description” tab | ≤ 1024 wrapped lines (`UI_DESC_LINES_MAX`), a longer text is cut | `ui_screens.c` |

Full descriptions: each text in its own `memory_alloc` buffer (length + 1), freed on eviction and in `game_meta_destroy` — the
memory counter returns to zero (tests check `memory_current == 0`). Work buffers (1 KiB + 16 KiB) only during a request.

## 5. Thread, cache, UI

`game_meta.c`: one thread, one request at a time, ≥ 2 s apart (descriptions, searches, automatic local-game lookups). UI thread:
`game_meta_description(id)` (short) and `game_meta_full_description(id, …, &revision)` (full; the 16 KiB are copied only when the
revision changes). States `LOADING` → `READY` / `MISSING` / `ERROR`. A request is sent when the short **or** the full entry is
missing or expired (a cache of the previous version without full texts: one request per game when it is first opened).

- `descriptions.bin` (unchanged, version 1): short descriptions, ≤ 256 entries.
- `descriptions-full.bin` (new): `"GMDF"`, version 1, count, entries `{u32 id, u32 source (AppID), u8 found, u64 time, u32 length,
  text}` most recently used first, CRC-32; `PrivateStore`, atomic write, the same lock `descriptions.lock`. A damaged file (CRC,
  invalid UTF-8, lengths) is dropped as a whole (diagnostic 12). A smaller budget at start: only the most recent entries that fit
  are loaded.
- Refresh: found after 30 days, "none" after 7 days (the old entry is shown until then); a changed AppID of a local game
  invalidates both entries. A network failure → `ERROR` at once, retried by itself after 60 s or at once with ✕ “Try again”
  (`UI_INTENT_DESC_RETRY` → `game_meta_retry`; still ≥ 2 s between requests).

UI (`ui_screens.c`, `app_shell.c`):

- Tab strip on the platform row (right side): L1 icon, “Info”, “Description”, R1 icon; the active tab underlined. Two tabs: L1 and
  R1 both switch. Hint bar of “Info”: L1 R1 “Description”.
- “Info” — as before; the short description under the facts (3–4 lines, "…"), “Loading the description…” („Wczytywanie opisu…”), “No description”,
  “Could not load the description”.
- “Description” — an opaque panel instead of the facts and the menu (the game title stays visible): BODY font, word wrap at spaces (Polish
  characters measured as whole UTF-8 characters, `ui_text_layout`), a scroll bar when the text is longer than the panel. D-pad
  up/down and the left stick (with the navigation's key repeat) scroll by 2 lines, L2/R2 by 10 lines; the position is clamped on
  screen. States: “Loading the description…”, “No description” (“The platform provides no description for this game.”), “Could not load the description”
  (“Check your internet connection and try again.”, hint ✕ “Try again” („Spróbuj ponownie”)). Hints: L1 R1 “Info”, D-pad “Scroll” („Przewiń”)
  and L2 R2 “Page” („Strona”; only when there is something to scroll), ✕ “Try again” (only after a failure), ○ “Back” („Wstecz”).
- Mechanics (no change in `navigation.c`): in the “Description” tab the `NAV_GAME` list has 3 rows and returns to the middle one; a move
  up/down is a scroll (`AppShell.desc_moves`), the screen applies the difference with clamping (`UiViewState.desc_top`). The menu
  row of “Info” is remembered and restored. Leaving the details (○, □ “Manage” („Zarządzaj”), Options) closes the tab; opening it
  again starts at the top. ✕ in “Description” never runs a menu item. △ no longer opens a description panel.
- L1/R1 were not used on the details screen before (in the library they switch the library tabs — another view).
- Help (`ui_screens_system.c`): the L1/R1 “Tabs” („Zakładki”) row — “Library: All, Installed, Favorites, DLC & more. Game
  details: Info, Description.”
- New UI strings are kept in one table `desc_texts` in `ui_screens.c` (for the future translation catalogue); UI text stays
  Polish for now.

## 6. Diagnostics `game.meta`

Codes and counts only (never names, queries, AppIDs, product ids or text): 1 description fetched (`error` 0 found, 1 none), 2
description — transient failure (−`STEAM_IO_*`), 3 player's search (result count), 4 search — failure, 5 automatic match (kind 1
search / 2 name from `steam_appid.txt`), 6 automatic lookup without a result (result count), 7 automatic lookup — failure, 8
`descriptions.bin` unreadable (errno), 9 save failed (errno), 10 player's change saved (kind), 11 player's change failed (errno),
**12 `descriptions-full.bin` unreadable / refused (errno, `EBADMSG` damaged), 13 saving `descriptions-full.bin` failed (errno),
14 player's “Try again” (0)** — new 2026-10-30. The modules `html_text.c`, `epic_library.c`, `gog_library.c` and the
provider hooks log nothing.

## 7. Tests (host)

- `tests.test_html_text` (new, ASan/UBSan, input without a NUL): structure, entities, UTF-8, cutting, truncated/hostile input,
  random data.
- `tests.test_steam_store`: `about_the_game` / `detailed_description`, 16 KiB cut, Polish → English.
- `tests.test_local_meta`: Steam full description from the disk without a request, an old cache without full texts, a provider
  hook (states, failure → retry, revision), entry and byte limits (64 and 512 MiB budgets), damaged file; offline = `ERROR`, not
  `LOADING`.
- `tests.test_gog_library`: `description` parser and the `pl-PL` → `en-US` request without a token (fake `api.gog.com`).
- `tests.test_gog_account`: the GOG provider's `description` hook after a sync.
- `tests.test_epic_library`: `description`/`longDescription`, `PS5ECAT2`, `PS5ECAT1` refused, the 4 MiB arena.
- `tests.test_epic_account`: the Epic provider's `description` hook after a sync (no requests).
- `tests.test_app_shell` (scenario 84): R1/L1, scrolling, L2/R2, ✕ “Try again”, back to the menu row.
- `tests.test_ui_screens`: scenes `details-description`, `details-description-open` (the “Description” tab), `details-description-loading`,
  `-empty`, `-error`, `-scrolled`, `details-local-no-description`, `help`.

## 8. PS5 trials

| No. | Trial | Expected |
| --- | --- | --- |
| D1 | A Steam game (e.g. with a Polish description): details → R1 | “Description” tab: paragraphs, lists with "–", Polish characters; scroll bar; L1 returns to “Info” on the same menu row |
| D2 | A long description: D-pad, left stick (held), L2/R2 | Smooth scrolling, stops at the top and the end, no "?" in the text |
| D3 | An Epic game after the first sync of the new version | The Epic catalog fetched again once; description from `longDescription` or the short one; no requests on later openings |
| D4 | A GOG game | Description in Polish (or English), no images or tags |
| D5 | A local game with / without an AppID | Steam description / “No description” in both tabs |
| D6 | A game without a description on its platform | “No description”, not “Loading…” |
| D7 | Offline (cable/Wi-Fi off), a game without a cached description | “Could not load the description”; with the network back ✕ “Try again” loads it |
| D8 | Offline, a game opened before | Both descriptions from the disk (`descriptions*.bin`) |
| D9 | Restart of the application | Descriptions without requests (no `game.meta` code 1 for games already seen) |
| D10 | `game.meta` logs after the trials | Codes/counts only (1, 2, 12–14), no names or texts |
