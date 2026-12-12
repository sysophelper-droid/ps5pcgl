/* SPDX-License-Identifier: GPL-3.0-or-later
 * SteamGridDB client stand-in for the native adapter harnesses (tests/test_native_adapter.py): the real
 * client and its TLS paths are tested in tests/test_steamgriddb.py; here the images worker's picker/apply
 * logic runs against a controllable listing and the cover fixture as every image. */
#include "steamgriddb.h"
#include "memory_budget.h"
#include "steam_transport.h"
#include "cover_image.h"
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
static atomic_int key_present, listing_mode;
static atomic_uint fetch_calls, list_calls;
static char last_url[SGDB_URL_MAX];
static const char *fixture;
void adapter_sgdb(int present, int mode, const char *image) { atomic_store(&key_present, present); atomic_store(&listing_mode, mode); fixture = image; }
unsigned adapter_sgdb_fetches(void) { return atomic_load(&fetch_calls); }
unsigned adapter_sgdb_lists(void) { return atomic_load(&list_calls); }
const char *adapter_sgdb_last_url(void) { return last_url; }
int sgdb_key_valid(const char *key) { size_t n = key ? strlen(key) : 0; return n >= SGDB_KEY_MIN && n <= SGDB_KEY_MAX; }
int sgdb_url_valid(const char *url, int thumb)
{
    const char *prefix = thumb ? "https://cdn2.steamgriddb.com/thumb/" : "https://cdn2.steamgriddb.com/grid/";
    return url && strlen(url) < SGDB_URL_MAX && !strncmp(url, prefix, strlen(prefix)) && strlen(url) == strlen(prefix) + 36;
}
int sgdb_key_load(const char *directory, char key[SGDB_KEY_MAX + 1])
{
    (void)directory; memset(key, 0, SGDB_KEY_MAX + 1);
    if (!atomic_load(&key_present)) return 1;
    snprintf(key, SGDB_KEY_MAX + 1, "0123456789abcdef0123456789abcdef"); return 0;
}
int sgdb_key_save(const char *directory, const char *key) { (void)directory; (void)key; return 0; }
int sgdb_key_remove(const char *directory) { (void)directory; return 0; }
int sgdb_grids(const char *key, uint32_t appid, SgdbGrid *out, unsigned capacity, unsigned *count, atomic_int *cancel)
{
    (void)cancel; atomic_fetch_add(&list_calls, 1); *count = 0;
    if (!sgdb_key_valid(key) || !appid) return SGDB_E_KEY;
    if (atomic_load(&listing_mode) == 1) return SGDB_E_KEY;
    if (atomic_load(&listing_mode) == 2) return STEAM_IO_DNS;
    for (unsigned i = 0; i < 2 && i < capacity; ++i) {
        memset(&out[i], 0, sizeof(out[i])); out[i].id = 1000u + i; out[i].width = 600; out[i].height = 900; out[i].png = (uint8_t)i;
        snprintf(out[i].url, sizeof(out[i].url), "https://cdn2.steamgriddb.com/grid/%032x.%s", 0xabc0u + i, i ? "png" : "jpg");
        snprintf(out[i].thumb, sizeof(out[i].thumb), "https://cdn2.steamgriddb.com/thumb/%032x.jpg", 0xabc0u + i);
        ++*count;
    }
    return 0;
}
/* Title search (2026-10-29): fixed answers by query - "Gra Jedna" one exact result (with a trademark sign), "Gra Dwie"
 * two exact ones (ambiguous), "Inna" one other game, "Pusta" a game without grids, anything else nothing. listing_mode
 * 1 refuses the key, 2 fails the transport, 4 answers 429 (Retry-After 1). Each game has two grids; the second scores higher. */
static atomic_uint search_calls, game_calls;
static char last_query[128];
unsigned adapter_sgdb_searches(void) { return atomic_load(&search_calls); }
unsigned adapter_sgdb_game_lists(void) { return atomic_load(&game_calls); }
const char *adapter_sgdb_last_query(void) { return last_query; }
static int fake_status(unsigned *retry_after)
{
    int mode = atomic_load(&listing_mode);
    if (retry_after) *retry_after = mode == 4 ? 1u : 0u;
    return mode == 1 ? SGDB_E_KEY : mode == 2 ? STEAM_IO_DNS : mode == 4 ? SGDB_E_RATE : 0;
}
int sgdb_search(const char *key, const char *query, SgdbGame *out, unsigned capacity, unsigned *count, unsigned *retry_after, atomic_int *cancel)
{
    (void)cancel; atomic_fetch_add(&search_calls, 1); *count = 0;
    if (!sgdb_key_valid(key) || !query) return SGDB_E_KEY;
    while (*query == ' ') ++query;
    size_t n = strlen(query); while (n && query[n - 1] == ' ') --n;
    snprintf(last_query, sizeof(last_query), "%.*s", (int)n, query);
    int rc = fake_status(retry_after); if (rc) return rc;
    static const struct { const char *query; uint32_t id; const char *name; } table[] = {
        {"Gra Jedna", 501, "Gra Jedna\xe2\x84\xa2"}, {"Gra Dwie", 502, "Gra Dwie"}, {"Gra Dwie", 503, "GRA: dwie"},
        {"Inna", 504, "Co\xc5\x9b innego"}, {"Pusta", 505, "Pusta"}};
    for (unsigned i = 0; i < sizeof(table) / sizeof(table[0]) && *count < capacity; ++i)
        if (!strcmp(table[i].query, last_query)) { memset(&out[*count], 0, sizeof(out[*count])); out[*count].id = table[i].id; snprintf(out[*count].name, sizeof(out[*count].name), "%s", table[i].name); ++*count; }
    return 0;
}
int sgdb_grids_game(const char *key, uint32_t game, SgdbGrid *out, unsigned capacity, unsigned *count, unsigned *retry_after, atomic_int *cancel)
{
    (void)cancel; atomic_fetch_add(&game_calls, 1); *count = 0;
    if (!sgdb_key_valid(key) || !game) return SGDB_E_KEY;
    int rc = fake_status(retry_after); if (rc) return rc;
    for (unsigned i = 0; game != 505 && i < 2 && i < capacity; ++i) {
        memset(&out[i], 0, sizeof(out[i])); out[i].id = game * 10u + i; out[i].score = i ? 5 : 1; out[i].width = 600; out[i].height = 900; out[i].png = (uint8_t)i;
        snprintf(out[i].url, sizeof(out[i].url), "https://cdn2.steamgriddb.com/grid/%032x.%s", game * 16u + i, i ? "png" : "jpg");
        snprintf(out[i].thumb, sizeof(out[i].thumb), "https://cdn2.steamgriddb.com/thumb/%032x.jpg", game * 16u + i);
        ++*count;
    }
    return 0;
}
int sgdb_fetch(const char *url, size_t limit, atomic_int *cancel, unsigned char **body, size_t *size)
{
    (void)cancel; atomic_fetch_add(&fetch_calls, 1);
    if (!sgdb_url_valid(url, 0) && !sgdb_url_valid(url, 1)) return STEAM_IO_PROTOCOL;
    if (limit != SGDB_IMAGE_MAX && limit != SGDB_THUMB_MAX) return STEAM_IO_PROTOCOL;
    if (atomic_load(&listing_mode) == 3) return STEAM_IO_NOT_FOUND;   /* the grid was deleted from cdn2 */
    snprintf(last_url, sizeof(last_url), "%s", url);
    FILE *f = fixture ? fopen(fixture, "rb") : NULL;
    if (!f) return STEAM_IO_ERROR;
    unsigned char *bytes = memory_alloc(limit);
    if (!bytes) { fclose(f); return STEAM_IO_LIMIT; }
    size_t n = fread(bytes, 1, limit, f); fclose(f);
    if (!n) { memory_free(bytes); return STEAM_IO_ERROR; }
    *body = bytes; *size = n; return 0;
}
