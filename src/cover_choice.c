/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Covers the player chose per game (provider asset or SteamGridDB) | Okładki wybrane przez gracza dla gry (zasób dostawcy lub SteamGridDB) */
#include "cover_choice.h"
#include "game_id.h"
#include "memory_budget.h"
#include "private_store.h"
#include "steam_vdf.h"
#include "steamgriddb.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(COVER_CHOICE_REF == SGDB_URL_MAX, "choice refs hold a SteamGridDB URL");
#define LINE_MAX_BYTES (11u + 1u + 1u + 1u + COVER_CHOICE_REF + 1u)
#define FILE_MAX (sizeof(COVER_CHOICE_MAGIC) + COVER_CHOICE_MAX * LINE_MAX_BYTES)

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static CoverChoice *table;          /* sorted by AppID, managed memory */
static unsigned table_count;
static char table_dir[1024];        /* directory the table was read from ("" = not read) */

int cover_choice_valid(const CoverChoice *c)
{
    if (!c || !c->appid || memchr(c->ref, 0, sizeof(c->ref)) == NULL) return 0;
    /* the game's own provider asset: a Steam artwork path, or another provider's asset name (Epic "cover"/"hero", GOG
     * "logo"/"tile"/"background": [a-z]{1,15}) - refused before, so choosing GOG's/Epic's own image failed (PS5 2026-10-29) */
    if (c->source == COVER_SOURCE_STEAM && !GAME_ID_IS_STEAM(c->appid)) {
        size_t n = 0; while (c->ref[n] >= 'a' && c->ref[n] <= 'z') ++n;
        return n >= 1 && n <= 15 && !c->ref[n];
    }
    if (c->source == COVER_SOURCE_STEAM) return steam_artwork_path_valid(c->ref);
    if (c->source == COVER_SOURCE_SGDB) return sgdb_url_valid(c->ref, 0);
    return 0;
}
int cover_choice_encode(const CoverChoice *e, unsigned count, char *out, size_t capacity, size_t *size)
{
    if ((!e && count) || !out || !size || count > COVER_CHOICE_MAX) { errno = EINVAL; return -1; }
    size_t n = (size_t)snprintf(out, capacity, "%s", COVER_CHOICE_MAGIC);
    if (n >= capacity) { errno = ENOSPC; return -1; }
    for (unsigned i = 0; i < count; ++i) {
        if (!cover_choice_valid(&e[i]) || (i && e[i - 1].appid >= e[i].appid)) { errno = EINVAL; return -1; }
        int w = snprintf(out + n, capacity - n, "%u %u %s\n", (unsigned)e[i].appid, (unsigned)e[i].source, e[i].ref);
        if (w < 0 || (size_t)w >= capacity - n) { errno = ENOSPC; return -1; }
        n += (size_t)w;
    }
    *size = n; return 0;
}
int cover_choice_decode(const char *text, size_t size, CoverChoice *e, unsigned capacity, unsigned *count)
{
    size_t magic = sizeof(COVER_CHOICE_MAGIC) - 1u;
    if (!text || !e || !count || size < magic || memcmp(text, COVER_CHOICE_MAGIC, magic) || memchr(text, 0, size)) { errno = EINVAL; return -1; }
    unsigned n = 0;
    for (size_t at = magic; at < size;) {
        const char *line = text + at, *end = memchr(line, '\n', size - at);
        if (!end || n >= capacity || (size_t)(end - line) >= LINE_MAX_BYTES) { errno = EINVAL; return -1; }
        char buf[LINE_MAX_BYTES]; memcpy(buf, line, (size_t)(end - line)); buf[end - line] = 0;
        at = (size_t)(end - text) + 1u;
        char *p = buf, *stop = NULL;
        if (*p < '1' || *p > '9') { errno = EINVAL; return -1; }
        unsigned long appid = strtoul(p, &stop, 10);
        if (stop == p || *stop != ' ' || appid > 0xffffffffu) { errno = EINVAL; return -1; }
        p = stop + 1;
        if ((*p != '1' && *p != '2') || p[1] != ' ') { errno = EINVAL; return -1; }
        CoverChoice c; memset(&c, 0, sizeof(c));
        c.appid = (uint32_t)appid; c.source = (uint8_t)(*p - '0'); p += 2;
        size_t len = strlen(p);
        if (!len || len >= sizeof(c.ref)) { errno = EINVAL; return -1; }
        memcpy(c.ref, p, len);
        if (!cover_choice_valid(&c) || (n && e[n - 1].appid >= c.appid)) { errno = EINVAL; return -1; }
        e[n++] = c;
    }
    *count = n; return 0;
}

static int open_store(PrivateStore *s, const char *dir) { return private_store_open(s, dir, COVER_CHOICE_LOCK); }
/* Under lock: the table of dir (read once; a damaged file = no choices, kept untouched until a write). A file that
 * could not be read (lock timeout, EPERM, EIO, too large) is not taken as empty: -1, read again next time, so a
 * later put never replaces the saved choices with only the new one. */
static int ensure_locked(const char *dir)
{
    if (!dir || dir[0] != '/' || strlen(dir) >= sizeof(table_dir)) { errno = EINVAL; return -1; }
    if (table && !strcmp(table_dir, dir)) return 0;
    memory_free(table); table = NULL; table_count = 0; table_dir[0] = 0;
    CoverChoice *t = memory_calloc(COVER_CHOICE_MAX, sizeof(*t));
    char *text = memory_alloc(FILE_MAX);
    if (!t || !text) { memory_free(t); memory_free(text); errno = ENOMEM; return -1; }
    PrivateStore s; size_t size = 0; int rc = -1; unsigned n = 0;
    if (!open_store(&s, dir)) { rc = private_store_read(&s, COVER_CHOICE_FILE, text, FILE_MAX, &size); private_store_close(&s); }
    if (rc < 0) { int error = errno ? errno : EIO; memset(text, 0, FILE_MAX); memory_free(text); memory_free(t); errno = error; return -1; }
    if (!rc && cover_choice_decode(text, size, t, COVER_CHOICE_MAX, &n)) n = 0;
    memset(text, 0, FILE_MAX); memory_free(text);
    table = t; table_count = n; snprintf(table_dir, sizeof(table_dir), "%s", dir);
    return 0;
}
static int write_locked(const char *dir)
{
    char *text = memory_alloc(FILE_MAX);
    if (!text) { errno = ENOMEM; return -1; }
    size_t size = 0; int rc = cover_choice_encode(table, table_count, text, FILE_MAX, &size);
    PrivateStore s;
    if (!rc) {
        if (open_store(&s, dir)) rc = -1;
        else {
            rc = table_count ? private_store_write(&s, COVER_CHOICE_FILE, text, size) : private_store_remove(&s, COVER_CHOICE_FILE);
            private_store_close(&s);
        }
    }
    int error = errno; memset(text, 0, size); memory_free(text); errno = error;
    return rc;
}
static int find_locked(uint32_t appid)
{
    unsigned lo = 0, hi = table_count;
    while (lo < hi) { unsigned mid = lo + (hi - lo) / 2u; if (table[mid].appid == appid) return (int)mid; if (table[mid].appid < appid) lo = mid + 1; else hi = mid; }
    return -1;
}
int cover_choice_get(const char *dir, uint32_t appid, CoverChoice *out)
{
    if (!appid || !out) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&lock);
    int rc = ensure_locked(dir);
    if (!rc) { int at = find_locked(appid); if (at < 0) rc = 1; else *out = table[at]; }
    pthread_mutex_unlock(&lock);
    return rc;
}
int cover_choice_put(const char *dir, const CoverChoice *c)
{
    if (!cover_choice_valid(c)) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&lock);
    int rc = ensure_locked(dir);
    if (!rc) {
        int at = find_locked(c->appid);
        CoverChoice old; memset(&old, 0, sizeof(old));
        if (at >= 0) { old = table[at]; table[at] = *c; }
        else if (table_count >= COVER_CHOICE_MAX) { errno = ENOSPC; rc = -1; }
        else {
            unsigned i = table_count;
            while (i && table[i - 1].appid > c->appid) { table[i] = table[i - 1]; --i; }
            table[i] = *c; ++table_count;
        }
        if (!rc && write_locked(dir)) {
            /* Not stored: the table goes back to what the file holds. */
            int error = errno;
            if (at >= 0) table[at] = old;
            else { int k = find_locked(c->appid); if (k >= 0) { memmove(&table[k], &table[k + 1], (table_count - (unsigned)k - 1u) * sizeof(*table)); --table_count; } }
            errno = error; rc = -1;
        }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}
int cover_choice_remove(const char *dir, uint32_t appid)
{
    if (!appid) { errno = EINVAL; return -1; }
    pthread_mutex_lock(&lock);
    int rc = ensure_locked(dir);
    if (!rc) {
        int at = find_locked(appid);
        if (at >= 0) {
            CoverChoice old = table[at];
            memmove(&table[at], &table[at + 1], (table_count - (unsigned)at - 1u) * sizeof(*table)); --table_count;
            if (write_locked(dir)) {
                int error = errno; unsigned i = table_count;
                while (i && table[i - 1].appid > old.appid) { table[i] = table[i - 1]; --i; }
                table[i] = old; ++table_count; errno = error; rc = -1;
            }
        }
    }
    pthread_mutex_unlock(&lock);
    return rc;
}
int cover_choice_clear(const char *dir)
{
    if (!dir || dir[0] != '/') { errno = EINVAL; return -1; }
    pthread_mutex_lock(&lock);
    memory_free(table); table = NULL; table_count = 0; table_dir[0] = 0;
    PrivateStore s; int rc = open_store(&s, dir);
    if (!rc) { rc = private_store_remove(&s, COVER_CHOICE_FILE); private_store_close(&s); }
    pthread_mutex_unlock(&lock);
    return rc;
}
void cover_choice_reset(void)
{
    pthread_mutex_lock(&lock);
    memory_free(table); table = NULL; table_count = 0; table_dir[0] = 0;
    pthread_mutex_unlock(&lock);
}
