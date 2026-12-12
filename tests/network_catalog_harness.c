/* SPDX-License-Identifier: GPL-3.0-or-later
 * NetworkClient catalog API for UI 2.0 (network_catalog_set_filter/window/
 * find/lookup, tests/test_network_catalog.py). A 20 000-entry catalog is
 * committed through the NETWORK_CLIENT_TEST hook (the same path as a metadata
 * cache load); every window is compared with the legacy 8-row page cursor,
 * the "not games" filter with an independent count, lookups with the input.
 * Exit 0 = pass; stdout: one JSON line with timings. ASan/UBSan. */
#include "network_client.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)
void diag_emit(diag_event event, int result, int error) { (void)event; (void)result; (void)error; }
int network_test_commit_catalog(NetworkClient *c, ContractApp *apps, uint32_t count);
void network_test_set_refresh(NetworkClient *c, int state, int failure, int code);
void network_test_set_auth(NetworkClient *c, int state, const char *owner);
void network_test_logout(NetworkClient *c);

enum { N = 20000, W = 64 };
static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u; }
static uint32_t rng = 30;
static uint32_t next(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

/* Rows of the current selection through the page cursor (independent path). */
static uint32_t pages(NetworkClient *c, uint32_t *ids, uint32_t capacity)
{
    NetworkStatus s;
    network_status(c, &s);
    while (s.licenses_page) { network_licenses_page(c, -1); network_status(c, &s); }
    uint32_t n = 0;
    for (;;) {
        for (uint32_t i = 0; i < s.licenses_count && n < capacity; ++i) ids[n++] = s.catalog_apps[i].appid;
        if (s.licenses_page + 1 >= s.licenses_pages) break;
        network_licenses_page(c, 1); network_status(c, &s);
    }
    return n;
}
static void compare_windows(NetworkClient *c, const uint32_t *ids, uint32_t total, ContractApp *win)
{
    uint32_t firsts[] = {0, 1, 7, 8, total / 2, total > W ? total - W : 0, total ? total - 1 : 0, total, total + 5};
    for (unsigned k = 0; k < sizeof(firsts) / sizeof(firsts[0]); ++k) {
        uint32_t got_total = 0;
        int n = network_catalog_window(c, firsts[k], W, win, &got_total);
        uint32_t want = firsts[k] < total ? (total - firsts[k] < W ? total - firsts[k] : W) : 0;
        CHECK(n == (int)want && got_total == total);
        for (int i = 0; i < n; ++i) {
            CHECK(win[i].appid == ids[firsts[k] + (uint32_t)i]);
            CHECK(network_catalog_find(c, win[i].appid) == (int)(firsts[k] + (uint32_t)i));
        }
    }
}

/* Epic playtime hook stand-in: odd local numbers (every 4th game here) known with playtime_minutes_for_test. */
static uint32_t playtime_minutes_for_test;
static unsigned fake_playtime(ContractApp *apps, uint32_t count)
{
    unsigned known = 0;
    for (uint32_t i = 0; i < count; ++i) {
        int k = GAME_ID_LOCAL(apps[i].appid) % 4 == 3;
        apps[i].has_playtime = k; apps[i].playtime_minutes = k ? playtime_minutes_for_test : 0; known += (unsigned)k;
    }
    return known;
}
int main(int argc, char **argv)
{
    CHECK(argc == 2);
    NetworkClient *c = network_create_with_store(argv[1]);
    CHECK(c);
    ContractApp *win = calloc(512, sizeof(*win));
    uint32_t *ids = calloc(N, sizeof(*ids));
    ContractApp *copy = calloc(N, sizeof(*copy));
    CHECK(win && ids && copy);
    uint32_t total = 0;
    ContractApp one;
    /* nothing committed: not ready */
    CHECK(network_catalog_window(c, 0, W, win, &total) == -1 && network_catalog_find(c, 1) == -1);
    CHECK(network_catalog_lookup(c, 1, &one) == -1 && network_catalog_set_filter(c, 0) == -1);
    CHECK(network_catalog_set_filter(c, -3) == -1 && errno == EINVAL && network_catalog_set_filter(c, 6) == -1 && errno == EINVAL);
    CHECK(network_catalog_window(NULL, 0, W, win, &total) == -1 && network_catalog_window(c, 0, W, NULL, &total) == -1 && errno == EINVAL);
    CHECK(network_catalog_lookup(c, 1, NULL) == -1 && errno == EINVAL);

    /* 20 000 owned apps, AppIDs ascending with gaps, mixed types and names */
    ContractApp *apps = memory_calloc(N, sizeof(*apps));
    CHECK(apps);
    static const char *names[] = {"Alpha", "Zeta", "Łódź", "", "Gra 1", "Ω", "beta"};
    uint32_t appid = 10, not_games = 0;
    for (uint32_t i = 0; i < N; ++i) {
        appid += 1 + next() % 7;
        apps[i].appid = appid;
        apps[i].app_type = (int)(next() % 3 ? 0 : 1 + next() % 5);
        not_games += apps[i].app_type != 0;
        apps[i].has_playtime = (int)(i % 3 != 0); apps[i].playtime_minutes = apps[i].has_playtime ? next() % 5000 : 0;
        snprintf(apps[i].name, sizeof(apps[i].name), "%s %05u", names[next() % 7], next() % 100000);
        snprintf(apps[i].source_type, sizeof(apps[i].source_type), "game");
    }
    memcpy(copy, apps, N * sizeof(*apps));
    CHECK(!network_test_commit_catalog(c, apps, N));
    NetworkStatus s;
    network_status(c, &s);
    CHECK(s.catalog && s.licenses_state == 2 && s.auth_state == 3 && s.catalog_filter == -1 && s.catalog_matches == N);

    /* every filter (with the not-games one) and sort: windows == pages */
    int filters[] = {-1, 0, NETWORK_FILTER_NOT_GAMES, 3};
    for (unsigned f = 0; f < 4; ++f)
        for (int sort = SORT_NAME_ASC; sort < SORT_COUNT; sort += 2) {
            CHECK(network_catalog_set_filter(c, filters[f]) == 0);
            CHECK(network_catalog_sort(c, sort, 0) >= 0);
            network_status(c, &s);
            CHECK(s.catalog_filter == filters[f]);
            uint32_t n = pages(c, ids, N);
            CHECK(n == s.catalog_matches);
            if (filters[f] == NETWORK_FILTER_NOT_GAMES) {
                CHECK(n == not_games && n > 0);
                for (uint32_t i = 0; i < n; ++i) { CHECK(!network_catalog_lookup(c, ids[i], &one) && one.app_type != 0); }
            }
            compare_windows(c, ids, n, win);
        }
    /* unchanged filter: no new revision, the page cursor stays */
    network_status(c, &s);
    network_licenses_page(c, 1); network_status(c, &s);
    uint32_t revision = s.revision, page = s.licenses_page;
    CHECK(network_catalog_set_filter(c, 3) == 0);
    network_status(c, &s);
    CHECK(s.revision == revision && s.licenses_page == page);
    /* a change resets the cursor */
    CHECK(network_catalog_set_filter(c, NETWORK_FILTER_NOT_GAMES) == 0);
    network_status(c, &s);
    CHECK(s.revision != revision && s.licenses_page == 0 && s.catalog_matches == not_games);
    /* a query narrows the selection; windows follow it */
    CHECK(!network_catalog_query(c, "gra"));
    network_status(c, &s);
    uint32_t n = pages(c, ids, N);
    CHECK(n == s.catalog_matches && n > 0 && n < not_games);
    compare_windows(c, ids, n, win);
    CHECK(!network_catalog_query(c, ""));
    /* the legacy cycle still runs from the not-games filter to "all" */
    network_catalog_filter(c); network_status(c, &s);
    CHECK(s.catalog_filter == -1 && s.catalog_matches == N);

    /* lookup: every owned app, any filter, plus gaps */
    CHECK(network_catalog_set_filter(c, 0) == 0);
    uint64_t t0 = now_us();
    for (uint32_t i = 0; i < N; ++i) {
        CHECK(network_catalog_lookup(c, copy[i].appid, &one) == 0 && !memcmp(&one, &copy[i], sizeof(one)));
        CHECK(network_owns_app(c, copy[i].appid) == 1);
    }
    uint64_t lookup_us = now_us() - t0;
    CHECK(network_catalog_lookup(c, copy[0].appid - 1, &one) == 1 && network_catalog_lookup(c, 0, &one) == 1);
    CHECK(network_catalog_lookup(c, copy[N - 1].appid + 1, &one) == 1 && network_owns_app(c, copy[N - 1].appid + 1) == 0);
    for (uint32_t i = 1; i < N; ++i)
        if (copy[i].appid > copy[i - 1].appid + 1) { CHECK(network_catalog_lookup(c, copy[i].appid - 1, &one) == 1); break; }
    CHECK(network_catalog_find(c, copy[0].appid - 1) == -1 && network_catalog_find(c, 0) == -1);

    /* cost: 2 000 random 64-row windows across the whole selection */
    network_status(c, &s);
    uint32_t matches = s.catalog_matches;
    t0 = now_us();
    for (unsigned k = 0; k < 2000; ++k) {
        uint32_t first = next() % matches;
        int got = network_catalog_window(c, first, W, win, &total);
        CHECK(got == (int)(matches - first < W ? matches - first : W) && total == matches);
    }
    uint64_t window_us = now_us() - t0;
    CHECK(window_us < 2000000u); /* generous: O(rows) per call, measured value printed */
    /* oversized requests are clamped to the selection */
    CHECK(network_catalog_window(c, 0, 512, win, &total) == 512 && network_catalog_window(c, 0, 0, NULL, &total) == 0 && total == matches);

    /* Item 66: aggregated library. Steam's 20 000 fill the total: an attached Epic part is dropped (counted). */
    ContractApp *epic = memory_calloc(300, sizeof(*epic));
    CHECK(epic);
    for (uint32_t i = 0; i < 300; ++i) {
        epic[i].appid = GAME_ID(PROVIDER_EPIC, 1 + i * 2); epic[i].app_type = i % 10 ? 0 : 1;
        snprintf(epic[i].name, sizeof(epic[i].name), "Epic %03u", i); snprintf(epic[i].source_type, sizeof(epic[i].source_type), "epic");
    }
    ContractApp *epic_copy = calloc(300, sizeof(*epic_copy));
    CHECK(epic_copy);
    memcpy(epic_copy, epic, 300 * sizeof(*epic));
    CHECK(!network_catalog_attach(c, PROVIDER_EPIC, epic, 300));
    network_status(c, &s);
    CHECK(s.library_dropped == 300 && s.library_providers == 1u && s.licenses_total == N && s.catalog_filter == 0);
    /* Steam with 1 000 games, then Epic: 1 300 entries, two platforms, the Epic part one contiguous range after Steam. */
    ContractApp *steam = memory_calloc(1000, sizeof(*steam));
    CHECK(steam);
    memcpy(steam, copy, 1000 * sizeof(*steam));
    CHECK(!network_test_commit_catalog(c, steam, 1000));
    /* The Epic part dropped over the total comes back in full once Steam leaves room (it is kept, not cut). */
    network_status(c, &s);
    CHECK(s.licenses_total == 1300 && s.library_dropped == 0 && s.library_providers == 3u && s.provider_games[PROVIDER_EPIC] == 270);
    /* Partly over the total: 19 900 Steam + 300 Epic keeps 100 Epic (lowest ids), drops 200; Steam back to 1 000
     * restores all 300 (regression: the cut entries used to be lost until Epic re-attached). */
    steam = memory_calloc(19900, sizeof(*steam));
    CHECK(steam);
    memcpy(steam, copy, 19900 * sizeof(*steam));
    CHECK(!network_test_commit_catalog(c, steam, 19900));
    network_status(c, &s);
    CHECK(s.licenses_total == N && s.library_dropped == 200 && s.library_providers == 3u);
    CHECK(network_catalog_lookup(c, epic_copy[99].appid, &one) == 0 && network_catalog_lookup(c, epic_copy[100].appid, &one) == 1);
    steam = memory_calloc(1000, sizeof(*steam));
    CHECK(steam);
    memcpy(steam, copy, 1000 * sizeof(*steam));
    CHECK(!network_test_commit_catalog(c, steam, 1000));
    network_status(c, &s);
    CHECK(s.licenses_total == 1300 && s.library_dropped == 0 && network_catalog_lookup(c, epic_copy[299].appid, &one) == 0);
    /* Attaching never touches the Steam refresh state (a refresh in flight, a failure banner). */
    network_test_set_refresh(c, 3, 7, 11);
    epic = memory_calloc(300, sizeof(*epic));
    CHECK(epic);
    memcpy(epic, epic_copy, 300 * sizeof(*epic));
    CHECK(!network_catalog_attach(c, PROVIDER_EPIC, epic, 300));
    network_status(c, &s);
    CHECK(s.refresh_state == 3 && s.licenses_failure == 7 && s.licenses_error == 11);
    network_test_set_refresh(c, 0, 0, 0);
    uint32_t steam_games = 0;
    for (uint32_t i = 0; i < 1000; ++i) steam_games += copy[i].app_type == 0;
    CHECK(s.licenses_total == 1300 && s.library_dropped == 0 && s.library_providers == 3u && s.provider_games[PROVIDER_STEAM] == steam_games &&
          s.provider_games[PROVIDER_EPIC] == 270 && s.catalog_counts[0] == steam_games + 270);
    CHECK(network_catalog_set_filter(c, -1) == 0 && network_catalog_set_providers(c, 1u << PROVIDER_EPIC) == 0);
    network_status(c, &s);
    CHECK(s.catalog_matches == 300 && s.catalog_providers == 1u << PROVIDER_EPIC);
    n = pages(c, ids, N);
    CHECK(n == 300);
    for (uint32_t i = 0; i < n; ++i) CHECK(GAME_ID_PROVIDER(ids[i]) == PROVIDER_EPIC);
    compare_windows(c, ids, n, win);
    CHECK(network_catalog_lookup(c, epic_copy[7].appid, &one) == 0 && !memcmp(&one, &epic_copy[7], sizeof(one)));
    CHECK(network_owns_app(c, epic_copy[299].appid) == 1 && network_owns_app(c, GAME_ID(PROVIDER_EPIC, 2)) == 0);
    CHECK(network_catalog_set_filter(c, 0) == 0);
    network_status(c, &s);
    CHECK(s.catalog_matches == 270);
    CHECK(network_catalog_set_providers(c, 0) == -1 && errno == EINVAL && network_catalog_set_providers(c, 1u << PROVIDER_COUNT) == -1);
    CHECK(network_catalog_set_providers(c, LIBRARY_PROVIDERS_ALL) == 0);
    network_status(c, &s);
    CHECK(s.catalog_matches == steam_games + 270);
    /* A new Steam part keeps the Epic part (and resets the provider selection). */
    steam = memory_calloc(1000, sizeof(*steam));
    CHECK(steam);
    memcpy(steam, copy + 1000, 1000 * sizeof(*steam));
    CHECK(!network_test_commit_catalog(c, steam, 1000));
    network_status(c, &s);
    CHECK(s.licenses_total == 1300 && s.library_providers == 3u && s.catalog_providers == LIBRARY_PROVIDERS_ALL);
    CHECK(network_catalog_lookup(c, epic_copy[0].appid, &one) == 0 && network_catalog_lookup(c, copy[1000].appid, &one) == 0 &&
          network_catalog_lookup(c, copy[0].appid, &one) == 1);
    /* Invalid parts are refused (and released); removing the Epic part leaves Steam alone. */
    ContractApp *bad = memory_calloc(2, sizeof(*bad));
    CHECK(bad);
    bad[0].appid = GAME_ID(PROVIDER_EPIC, 5); bad[1].appid = 77;   /* a Steam id in the Epic part */
    CHECK(network_catalog_attach(c, PROVIDER_EPIC, bad, 2) == -1 && errno == EINVAL);
    bad = memory_calloc(2, sizeof(*bad));
    CHECK(bad);
    CHECK(network_catalog_attach(c, PROVIDER_STEAM, bad, 2) == -1 && errno == EINVAL);
    bad = memory_calloc(LIBRARY_EPIC_MAX + 1, sizeof(*bad));
    CHECK(bad);
    for (uint32_t i = 0; i <= LIBRARY_EPIC_MAX; ++i) bad[i].appid = GAME_ID(PROVIDER_EPIC, i + 1);
    CHECK(network_catalog_attach(c, PROVIDER_EPIC, bad, LIBRARY_EPIC_MAX + 1) == -1 && errno == EINVAL);
    CHECK(!network_catalog_attach(c, PROVIDER_EPIC, NULL, 0));
    network_status(c, &s);
    CHECK(s.licenses_total == 1000 && s.library_providers == 1u && s.provider_games[PROVIDER_EPIC] == 0);
    /* A Steam AppID >= 2^28 has no game id: refused (Steam alone, no-copy path too), never taken for another platform. */
    ContractApp *foreign = memory_calloc(2, sizeof(*foreign));
    CHECK(foreign);
    foreign[0].appid = 10; foreign[1].appid = GAME_ID(PROVIDER_EPIC, 1);
    errno = 0;
    CHECK(network_test_commit_catalog(c, foreign, 2) == -1 && errno == EINVAL);
    memory_free(foreign);
    network_status(c, &s);
    CHECK(s.licenses_total == 1000 && s.library_providers == 1u);
    free(epic_copy);

    /* signed out: everything not ready again */
    CHECK(!network_test_commit_catalog(c, NULL, 0));
    CHECK(network_catalog_window(c, 0, W, win, &total) == -1 && network_catalog_find(c, copy[0].appid) == -1);
    CHECK(network_catalog_lookup(c, copy[0].appid, &one) == -1 && network_catalog_set_filter(c, 0) == -1);

    /* Item 15: no Steam account. An Epic part alone becomes the catalog: browse, search, sort, lookup. */
    epic = memory_calloc(300, sizeof(*epic));
    CHECK(epic);
    for (uint32_t i = 0; i < 300; ++i) {
        epic[i].appid = GAME_ID(PROVIDER_EPIC, 1 + i * 2); epic[i].app_type = i % 10 ? 0 : 1;
        snprintf(epic[i].name, sizeof(epic[i].name), "Epic %03u", i); snprintf(epic[i].source_type, sizeof(epic[i].source_type), "epic");
    }
    ContractApp *epic_keep = calloc(300, sizeof(*epic_keep));
    CHECK(epic_keep);
    memcpy(epic_keep, epic, 300 * sizeof(*epic));
    network_status(c, &s);
    CHECK(s.auth_state != 3 && s.auth_state != 7 && !s.catalog_query[0]);
    CHECK(!network_catalog_attach(c, PROVIDER_EPIC, epic, 300));
    network_status(c, &s);
    CHECK(s.catalog && s.licenses_state == 2 && s.licenses_total == 300 && s.library_providers == 1u << PROVIDER_EPIC);
    CHECK(network_library_usable(&s) && !network_steam_known(&s) && !strcmp(network_library_owner(&s), NETWORK_LIBRARY_OTHERS));
    CHECK(network_catalog_set_filter(c, 0) == 0 && network_catalog_window(c, 0, W, win, &total) == W && total == 270);
    CHECK(network_catalog_lookup(c, epic_keep[5].appid, &one) == 0 && !strcmp(one.name, "Epic 005"));
    CHECK(network_owns_app(c, epic_keep[5].appid) == 1 && network_owns_app(c, copy[0].appid) == -1 && network_owns_app_live(c, copy[0].appid) == -1);
    CHECK(!network_catalog_query(c, "epic 01") && network_catalog_sort(c, SORT_NAME_DESC, epic_keep[12].appid) >= 0);
    network_status(c, &s);
    CHECK(s.catalog_matches == 9 && s.catalog_sort == SORT_NAME_DESC);
    CHECK(!network_catalog_query(c, ""));
    /* Epic playtime (docs/PLAYTIME.md): the hook fills the part on attach; a refresh runs the stored part through it again. */
    CHECK(network_catalog_lookup(c, epic_keep[5].appid, &one) == 0 && !one.has_playtime);
    playtime_minutes_for_test = 42;
    network_set_playtime_hook(fake_playtime);
    CHECK(network_catalog_playtime_refresh(c) == 0);
    CHECK(network_catalog_lookup(c, epic_keep[5].appid, &one) == 0 && one.has_playtime && one.playtime_minutes == 42);
    CHECK(network_catalog_lookup(c, epic_keep[4].appid, &one) == 0 && !one.has_playtime);   /* the hook's "no data" */
    network_set_playtime_hook(NULL);
    /* Steam signs in: both libraries; Steam's sign-out (QR cancel, logout) never removes the Epic games. */
    steam = memory_calloc(1000, sizeof(*steam));
    CHECK(steam);
    memcpy(steam, copy, 1000 * sizeof(*steam));
    CHECK(!network_test_commit_catalog(c, steam, 1000));
    network_status(c, &s);
    CHECK(s.licenses_total == 1300 && s.library_providers == 3u && network_library_usable(&s) && !strcmp(network_library_owner(&s), s.auth_steam_id));
    /* Items 6/1: offline start (7, saved owner) keeps the whole library usable (names, search, lookup, saved licences). */
    network_test_set_auth(c, 7, "76561190000000042");
    network_status(c, &s);
    CHECK(s.licenses_total == 1300 && network_library_usable(&s) && network_steam_known(&s));
    CHECK(network_catalog_set_filter(c, -1) == 0 && network_catalog_window(c, 0, W, win, &total) == W && total == 1300);
    CHECK(network_catalog_lookup(c, copy[3].appid, &one) == 0 && !strcmp(one.name, copy[3].name));
    CHECK(!network_catalog_query(c, "epic") && !network_catalog_query(c, "") && network_catalog_sort(c, SORT_NAME_ASC, 0) >= 0);
    CHECK(network_owns_app_live(c, copy[3].appid) == -2 && network_owns_app(c, copy[3].appid) == 1);
    /* 7 without an owner (or any other unknown state): Steam's games leave, Epic's stay. */
    network_test_set_auth(c, 9, "");
    network_status(c, &s);
    CHECK(s.licenses_total == 300 && s.library_providers == 1u << PROVIDER_EPIC && network_library_usable(&s));
    CHECK(network_catalog_lookup(c, copy[3].appid, &one) == 1 && network_catalog_lookup(c, epic_keep[0].appid, &one) == 0);
    CHECK(network_owns_app(c, copy[3].appid) == -1 && network_owns_app_live(c, copy[3].appid) == -1);
    steam = memory_calloc(1000, sizeof(*steam));
    CHECK(steam);
    memcpy(steam, copy, 1000 * sizeof(*steam));
    CHECK(!network_test_commit_catalog(c, steam, 1000));
    network_status(c, &s);
    CHECK(s.licenses_total == 1300);
    /* Titles of installed games (backlog defect "zainstalowane gry wylogowanego dostawcy bez nazw"): a Steam and an Epic
     * game are installed; their names are kept in titles.bin and outlive each provider's sign-out. */
    ContractApp named_steam, named_epic, title;
    uint32_t installed[3] = {epic_keep[5].appid, copy[7].appid, GAME_ID(PROVIDER_EPIC, 0x0ffffff0u)};   /* the last one: unknown */
    CHECK(network_catalog_lookup(c, installed[0], &named_epic) == 0 && network_catalog_lookup(c, installed[1], &named_steam) == 0);
    CHECK(named_epic.name[0] && named_steam.name[0]);
    CHECK(network_title_lookup(c, installed[1], &title) == 0 && !strcmp(title.name, named_steam.name));
    CHECK(network_titles_keep(c, installed, 3) == 0);
    CHECK(network_title_lookup(c, installed[2], &title) == 1);   /* no name known: none invented */
    CHECK(network_titles_keep(c, NULL, 1) == -1 && network_titles_keep(c, (uint32_t[]){0}, 1) == -1);
    network_test_logout(c);
    network_status(c, &s);
    CHECK(network_catalog_lookup(c, installed[1], &one) == 1);   /* Steam's part left the catalog ... */
    CHECK(network_title_lookup(c, installed[1], &title) == 2 && !strcmp(title.name, named_steam.name) && title.appid == installed[1]);
    CHECK(network_launch_sign_in(&s, 1u << PROVIDER_EPIC, installed[1]) == PROVIDER_STEAM);   /* ... launch: sign in to Steam */
    CHECK(network_launch_sign_in(&s, 1u << PROVIDER_EPIC, installed[0]) == -1 && network_launch_sign_in(&s, 0, installed[0]) == PROVIDER_EPIC);
    CHECK(network_titles_keep(c, installed, 2) == 0);           /* a scan while Steam is signed out keeps its name */
    CHECK(network_title_lookup(c, installed[1], &title) == 2 && !strcmp(title.name, named_steam.name));
    {   /* Another start: the names come from titles.bin. */
        NetworkClient *again = network_create_with_store(argv[1]);
        CHECK(again && network_title_lookup(again, installed[0], &title) == 1);   /* RAM only until the first keep */
        CHECK(network_titles_keep(again, installed, 2) == 0);
        CHECK(network_title_lookup(again, installed[0], &title) == 2 && !strcmp(title.name, named_epic.name));
        CHECK(network_title_lookup(again, installed[1], &title) == 2 && !strcmp(title.name, named_steam.name));
        CHECK(network_titles_keep(again, installed, 1) == 0 && network_title_lookup(again, installed[1], &title) == 1);   /* uninstalled */
        network_destroy(again);
    }
    CHECK(network_titles_keep(c, installed, 2) == 0);
    network_status(c, &s);
    CHECK(s.logout_state == LOGOUT_COMPLETE && s.licenses_total == 300 && network_library_usable(&s) && !network_steam_known(&s));
    CHECK(network_catalog_window(c, 0, W, win, &total) == W && total == 300);
    steam = memory_calloc(1000, sizeof(*steam));
    CHECK(steam);
    memcpy(steam, copy, 1000 * sizeof(*steam));
    CHECK(!network_test_commit_catalog(c, steam, 1000));
    CHECK(!network_test_commit_catalog(c, NULL, 0));   /* QR start / cancel of Steam */
    network_status(c, &s);
    CHECK(s.licenses_total == 300 && s.library_providers == 1u << PROVIDER_EPIC && network_catalog_lookup(c, epic_keep[299].appid, &one) == 0);
    /* Epic signs out too: no library at all (signed out, not an empty library). */
    CHECK(!network_catalog_attach(c, PROVIDER_EPIC, NULL, 0));
    network_status(c, &s);
    CHECK(!s.catalog && s.licenses_state == 0 && !network_library_usable(&s) && !network_library_owner(&s)[0]);
    CHECK(network_catalog_window(c, 0, W, win, &total) == -1 && network_catalog_lookup(c, epic_keep[0].appid, &one) == -1);
    CHECK(network_title_lookup(c, installed[0], &title) == 2 && !strcmp(title.name, named_epic.name));   /* Epic signed out too */
    CHECK(network_title_lookup(c, installed[1], &title) == 2 && !strcmp(title.name, named_steam.name));
    free(epic_keep);
    network_destroy(c);
    MemoryStats ms;
    memory_stats(&ms);
    CHECK(ms.current == 0);
    free(win); free(ids); free(copy);
    printf("{\"catalog\":true,\"entries\":%u,\"not_games\":%u,\"lookup_us_per_call\":%.3f,\"window64_us_per_call\":%.3f}\n", N, not_games,
           (double)lookup_us / N, (double)window_us / 2000.0);
    return 0;
}
