/* SPDX-License-Identifier: GPL-3.0-or-later
 * O14 (tests/test_network_catalog.py): network_catalog_set_view (type filter + provider mask in one step) against the
 * old two-step path (network_catalog_set_filter, then network_catalog_set_providers) on two clients holding the same
 * 20 000-entry, four-platform catalog: after every transition (all filters x all masks, queries incl. an empty
 * selection, every sort, pages moved first) the published view, windows, positions and the sort's preserved row are
 * identical, and the one-step path computes the selection at most once (the old one once per changed parameter).
 * argv[4] "bench": tab switches timed both ways. Exit 0 = pass; stdout: one JSON line. */
#include "network_client.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include "library_merge.h"
#include "library_sort.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #cond); exit(1); } } while (0)
void diag_emit(diag_event event, int result, int error) { (void)event; (void)result; (void)error; }
int network_test_commit_catalog(NetworkClient *c, ContractApp *apps, uint32_t count);
unsigned long network_test_view_computes(void);

enum { N = 20000, W = 64, STEAM_N = 16000, EPIC_N = 2000, GOG_N = 1500, LOCAL_N = 500 };
static uint64_t now_us(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000000u + (uint64_t)t.tv_nsec / 1000u; }
static uint32_t rng = 14;
static uint32_t next(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static ContractApp *parts[PROVIDER_COUNT]; static const uint32_t part_n[PROVIDER_COUNT] = {STEAM_N, EPIC_N, GOG_N, LOCAL_N};
static void make_parts(void)
{
    static const char *names[] = {"Alpha", "Zeta", "Łódź", "", "Gra 1", "Ω", "beta"};
    for (unsigned p = 0; p < PROVIDER_COUNT; ++p) {
        CHECK((parts[p] = calloc(part_n[p], sizeof(ContractApp))));
        uint32_t local = 10;
        for (uint32_t i = 0; i < part_n[p]; ++i) {
            ContractApp *a = &parts[p][i];
            local += 1 + next() % 7; a->appid = GAME_ID(p, local);
            a->app_type = (int)(next() % 3 ? 0 : 1 + next() % 5);
            a->has_playtime = (int)(i % 3 != 0); a->playtime_minutes = a->has_playtime ? next() % 5000 : 0;
            snprintf(a->name, sizeof(a->name), "%s %05u", names[next() % 7], next() % 100000);
            snprintf(a->source_type, sizeof(a->source_type), "%s", game_id_provider_key(p));
        }
    }
}
static NetworkClient *client(const char *store)
{
    NetworkClient *c = network_create_with_store(store);
    CHECK(c);
    for (unsigned p = 0; p < PROVIDER_COUNT; ++p) {
        ContractApp *apps = memory_calloc(part_n[p], sizeof(*apps));
        CHECK(apps);
        memcpy(apps, parts[p], part_n[p] * sizeof(*apps));
        CHECK(p == PROVIDER_STEAM ? !network_test_commit_catalog(c, apps, part_n[p]) : !network_catalog_attach(c, p, apps, part_n[p]));
    }
    NetworkStatus s; network_status(c, &s);
    CHECK(s.licenses_total == N && s.library_providers == LIBRARY_PROVIDERS_ALL && s.catalog_providers == LIBRARY_PROVIDERS_ALL);
    return c;
}
/* old path: what the bridge did before O14 */
static int two_step(NetworkClient *c, int filter, unsigned providers)
{
    if (network_catalog_set_filter(c, filter)) return -1;
    return network_catalog_set_providers(c, providers);
}
static ContractApp wa[W], wb[W];
static uint64_t compared;
static void same_view(NetworkClient *a, NetworkClient *b)
{
    NetworkStatus x, y; network_status(a, &x); network_status(b, &y);
    CHECK(x.catalog_filter == y.catalog_filter && x.catalog_providers == y.catalog_providers && x.catalog_sort == y.catalog_sort);
    CHECK(x.catalog_matches == y.catalog_matches && x.licenses_page == y.licenses_page && x.licenses_pages == y.licenses_pages);
    CHECK(x.licenses_count == y.licenses_count && !memcmp(x.catalog_apps, y.catalog_apps, sizeof(x.catalog_apps)));
    CHECK(!strcmp(x.catalog_query, y.catalog_query) && x.licenses_state == y.licenses_state && x.catalog == y.catalog);
    CHECK(!x.catalog_matches ? x.licenses_pages == 1 && !x.licenses_count : 1);   /* empty selection: one empty page */
    uint32_t m = x.catalog_matches, firsts[] = {0, m / 2, m > W ? m - W : 0, m ? m - 1 : 0};
    for (unsigned k = 0; k < 4; ++k) {
        uint32_t ta = 0, tb = 0;
        int na = network_catalog_window(a, firsts[k], W, wa, &ta), nb = network_catalog_window(b, firsts[k], W, wb, &tb);
        CHECK(na == nb && ta == tb && ta == m && (na <= 0 || !memcmp(wa, wb, (size_t)na * sizeof(*wa))));
        if (na > 0) { uint32_t id = wa[next() % (uint32_t)na].appid; CHECK(network_catalog_find(a, id) == network_catalog_find(b, id)); }
        ++compared;
    }
    for (unsigned p = 0; p < PROVIDER_COUNT; ++p) {   /* an id that may be filtered out: same answer */
        uint32_t id = parts[p][next() % part_n[p]].appid;
        CHECK(network_catalog_find(a, id) == network_catalog_find(b, id));
    }
}
static const int filters[] = {-1, NETWORK_FILTER_NOT_GAMES, 0, 1, 2, 3, 4, 5};
enum { FILTERS = sizeof(filters) / sizeof(filters[0]) };
static uint64_t transitions, both_changed;
static void transition(NetworkClient *a, NetworkClient *b, int filter, unsigned providers)
{
    NetworkStatus before; network_status(b, &before);
    unsigned changed = (before.catalog_filter != filter) + (before.catalog_providers != providers);
    NetworkStatus ra; network_status(a, &ra);
    unsigned long v0 = network_test_view_computes();
    CHECK(two_step(a, filter, providers) == 0);
    unsigned long v1 = network_test_view_computes();
    CHECK(network_catalog_set_view(b, filter, providers) == 0);
    unsigned long v2 = network_test_view_computes();
    CHECK(v1 - v0 == changed && v2 - v1 == (changed ? 1u : 0u));   /* old: one per changed parameter; new: at most one */
    NetworkStatus after_a, after_b; network_status(a, &after_a); network_status(b, &after_b);
    CHECK(after_a.revision - ra.revision == changed && after_b.revision - before.revision == (changed ? 1u : 0u));   /* published once (none on a no-op) */
    ++transitions; both_changed += changed == 2;
    same_view(a, b);
}
static void move_pages(NetworkClient *a, NetworkClient *b)
{
    int steps = (int)(next() % 6), dir = next() % 2 ? 1 : -1;
    for (int i = 0; i < steps; ++i) { network_licenses_page(a, dir); network_licenses_page(b, dir); }
    same_view(a, b);
}
static void bench(NetworkClient *c, int rounds, double *old_us, double *new_us, double *old_views, double *new_views)
{
    /* the tab changes that move both: Steam (games of Steam) <-> DLC i inne (not games, every platform), Epic <-> DLC i inne */
    static const struct { int filter; unsigned providers; } tabs[] = {{0, 1u << PROVIDER_STEAM}, {NETWORK_FILTER_NOT_GAMES, LIBRARY_PROVIDERS_ALL},
                                                                     {0, 1u << PROVIDER_EPIC}, {NETWORK_FILTER_NOT_GAMES, LIBRARY_PROVIDERS_ALL}};
    for (int pass = 0; pass < 2; ++pass) {
        CHECK(network_catalog_set_view(c, -1, LIBRARY_PROVIDERS_ALL) == 0);
        unsigned long v0 = network_test_view_computes(); uint64_t t0 = now_us();
        for (int r = 0; r < rounds; ++r) CHECK((pass ? network_catalog_set_view(c, tabs[r % 4].filter, tabs[r % 4].providers) : two_step(c, tabs[r % 4].filter, tabs[r % 4].providers)) == 0);
        double us = (double)(now_us() - t0) / rounds, views = (double)(network_test_view_computes() - v0) / rounds;
        if (pass) { *new_us = us; *new_views = views; } else { *old_us = us; *old_views = views; }
    }
}
int main(int argc, char **argv)
{
    CHECK(argc == 4 || argc == 5);   /* three empty store directories [bench] */
    make_parts();
    NetworkClient *a = client(argv[1]), *b = client(argv[2]);
    if (argc == 5 && !strcmp(argv[4], "bench")) {
        double ou, nu, ov, nv; bench(b, 4000, &ou, &nu, &ov, &nv);
        CHECK(ov == 2.0 && nv == 1.0);
        printf("{\"bench\":true,\"entries\":%u,\"switches\":4000,\"old_us_per_switch\":%.2f,\"new_us_per_switch\":%.2f,\"old_views_per_switch\":%.2f,\"new_views_per_switch\":%.2f}\n",
               N, ou, nu, ov, nv);
        network_destroy(a); network_destroy(b);
        return 0;
    }
    /* arguments and readiness: nothing changes on a refusal */
    NetworkStatus s0, s1; network_status(b, &s0);
    CHECK(network_catalog_set_view(NULL, 0, 1) == -1 && errno == EINVAL);
    CHECK(network_catalog_set_view(b, -3, 1) == -1 && errno == EINVAL && network_catalog_set_view(b, 6, 1) == -1 && errno == EINVAL);
    CHECK(network_catalog_set_view(b, 0, 0) == -1 && errno == EINVAL && network_catalog_set_view(b, 0, 1u << PROVIDER_COUNT) == -1 && errno == EINVAL);
    CHECK(network_catalog_set_view(b, 3, LIBRARY_PROVIDERS_ALL | 1u << PROVIDER_COUNT) == -1 && errno == EINVAL);
    network_status(b, &s1);
    CHECK(s1.catalog_filter == s0.catalog_filter && s1.catalog_providers == s0.catalog_providers && s1.revision == s0.revision);
    {
        NetworkClient *empty = network_create_with_store(argv[3]);
        CHECK(empty && network_catalog_set_view(empty, 0, 1) == -1);   /* nothing committed: not ready */
        network_destroy(empty);
    }
    /* unchanged: no recompute, no new revision */
    unsigned long v = network_test_view_computes();
    CHECK(network_catalog_set_view(b, s0.catalog_filter, s0.catalog_providers) == 0 && network_test_view_computes() == v);
    network_status(b, &s1); CHECK(s1.revision == s0.revision);
    same_view(a, b);

    /* every (filter, mask) from a few starting views, then random walks over queries, sorts and pages */
    static const char *queries[] = {"", "a", "gra 1", "łódź", "zz-nothing-matches"};
    for (int f0 = 0; f0 < FILTERS; f0 += 3)
        for (unsigned m0 = 1; m0 <= LIBRARY_PROVIDERS_ALL; m0 += 7)
            for (int f = 0; f < FILTERS; ++f)
                for (unsigned m = 1; m <= LIBRARY_PROVIDERS_ALL; ++m) {
                    transition(a, b, filters[f0], m0); move_pages(a, b);
                    transition(a, b, filters[f], m);
                }
    for (unsigned q = 0; q < sizeof(queries) / sizeof(queries[0]); ++q)
        for (int sort = 0; sort < SORT_COUNT; ++sort) {
            CHECK(network_catalog_query(a, queries[q]) == 0 && network_catalog_query(b, queries[q]) == 0);
            CHECK(network_catalog_sort(a, sort, 0) == network_catalog_sort(b, sort, 0));
            same_view(a, b);
            for (int k = 0; k < 60; ++k) {
                move_pages(a, b);
                transition(a, b, filters[next() % FILTERS], 1u + next() % LIBRARY_PROVIDERS_ALL);
                /* identity preservation after the change: the sort keeps a selected game's row on both */
                NetworkStatus x; network_status(b, &x);
                if (x.licenses_count && k % 10 == 0) {
                    uint32_t id = x.catalog_apps[next() % x.licenses_count].appid;
                    CHECK(network_catalog_sort(a, sort, id) == network_catalog_sort(b, sort, id));
                    same_view(a, b);
                }
            }
        }
    CHECK(network_catalog_query(a, "") == 0 && network_catalog_query(b, "") == 0);
    double ou, nu, ov, nv; bench(b, 400, &ou, &nu, &ov, &nv);   /* (ASan: counts only, times printed) */
    CHECK(ov == 2.0 && nv == 1.0);
    network_destroy(a); network_destroy(b);
    for (unsigned p = 0; p < PROVIDER_COUNT; ++p) free(parts[p]);
    MemoryStats ms; memory_stats(&ms); CHECK(ms.current == 0);
    printf("{\"view\":true,\"entries\":%u,\"transitions\":%llu,\"both_changed\":%llu,\"windows_compared\":%llu,\"old_views_per_switch\":%.2f,\"new_views_per_switch\":%.2f}\n",
           N, (unsigned long long)transitions, (unsigned long long)both_changed, (unsigned long long)compared, ov, nv);
    return 0;
}
