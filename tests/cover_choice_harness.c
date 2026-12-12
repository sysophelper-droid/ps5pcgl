/* SPDX-License-Identifier: GPL-3.0-or-later
 * Custom cover choices (src/cover_choice.c): codec, validation of both sources, the private store
 * (0600 file, atomic replace, reload, logout clear), damaged files. Run by tests/test_cover_choice.py. */
#include "cover_choice.h"
#include "game_id.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#define CHECK(x, code) do { if (!(x)) { fprintf(stderr, "check failed line %d: %s\n", __LINE__, #x); return code; } } while (0)
static CoverChoice make(uint32_t appid, int source, const char *ref)
{
    CoverChoice c; memset(&c, 0, sizeof(c)); c.appid = appid; c.source = (uint8_t)source; snprintf(c.ref, sizeof(c.ref), "%s", ref); return c;
}
#define GRID "https://cdn2.steamgriddb.com/grid/0123456789abcdef0123456789abcdef.png"
static int codec(void)
{
    CoverChoice in[3] = {make(10, COVER_SOURCE_STEAM, "library_600x900_2x.jpg"), make(20, COVER_SOURCE_SGDB, GRID),
                         make(30, COVER_SOURCE_STEAM, "0123456789abcdef0123456789abcdef01234567/library_600x900.jpg")};
    char text[2048]; size_t size = 0;
    CHECK(!cover_choice_encode(in, 3, text, sizeof(text), &size), 1);
    CHECK(size > 8 && !memcmp(text, COVER_CHOICE_MAGIC, 8), 2);
    CoverChoice out[4]; unsigned n = 0;
    CHECK(!cover_choice_decode(text, size, out, 4, &n) && n == 3 && !memcmp(out, in, sizeof(in)), 3);
    CHECK(cover_choice_decode(text, size, out, 2, &n) == -1 && errno == EINVAL, 4);          /* capacity */
    /* invalid entries: never written, never read */
    const char *bad_refs[][2] = {{"1", "../x.jpg"}, {"1", "header.gif"}, {"1", "a/b.jpg"}, {"2", "http://cdn2.steamgriddb.com/grid/0123456789abcdef0123456789abcdef.png"},
                                 {"2", "https://www.steamgriddb.com/grid/0123456789abcdef0123456789abcdef.png"},
                                 {"2", "https://cdn2.steamgriddb.com/thumb/0123456789abcdef0123456789abcdef.jpg"},
                                 {"2", "https://cdn2.steamgriddb.com/grid/0123456789ABCDEF0123456789abcdef.png"}, {"3", "header.jpg"}, {"0", "header.jpg"}};
    for (unsigned i = 0; i < sizeof(bad_refs) / sizeof(bad_refs[0]); ++i) {
        CoverChoice c = make(5, atoi(bad_refs[i][0]), bad_refs[i][1]);
        CHECK(!cover_choice_valid(&c) && cover_choice_encode(&c, 1, text, sizeof(text), &size) == -1, 10 + (int)i);
        char line[300]; int len = snprintf(line, sizeof(line), "%s5 %s %s\n", COVER_CHOICE_MAGIC, bad_refs[i][0], bad_refs[i][1]);
        CHECK(cover_choice_decode(line, (size_t)len, out, 4, &n) == -1, 30 + (int)i);
    }
    /* other providers' own assets (PS5 2026-10-29: GOG "logo"/"tile", Epic "cover" refused before): a short name for
     * their games, never a path; Steam games keep the Steam path rule */
    {   uint32_t gog = GAME_ID(PROVIDER_GOG, 7), epic = GAME_ID(PROVIDER_EPIC, 3);
        CoverChoice ok1 = make(gog, COVER_SOURCE_STEAM, "logo"), ok2 = make(epic, COVER_SOURCE_STEAM, "cover"),
                    bad1 = make(gog, COVER_SOURCE_STEAM, "../x"), bad2 = make(gog, COVER_SOURCE_STEAM, "Logo"),
                    bad3 = make(gog, COVER_SOURCE_STEAM, "abcdefghijklmnop"), bad4 = make(5, COVER_SOURCE_STEAM, "logo");
        CHECK(cover_choice_valid(&ok1) && cover_choice_valid(&ok2), 60);
        CHECK(!cover_choice_valid(&bad1) && !cover_choice_valid(&bad2) && !cover_choice_valid(&bad3) && !cover_choice_valid(&bad4), 61);
        CoverChoice pair[2] = {ok2, ok1}; if (pair[0].appid > pair[1].appid) { CoverChoice t = pair[0]; pair[0] = pair[1]; pair[1] = t; }
        CHECK(!cover_choice_encode(pair, 2, text, sizeof(text), &size) && !cover_choice_decode(text, size, out, 4, &n) && n == 2, 62);
    }
    const char *damaged[] = {"PS5CCH2\n", COVER_CHOICE_MAGIC "10 1 header.jpg", COVER_CHOICE_MAGIC "0 1 header.jpg\n",
                             COVER_CHOICE_MAGIC "20 1 header.jpg\n10 1 header.jpg\n", COVER_CHOICE_MAGIC "10 1 header.jpg\n10 1 header.jpg\n",
                             COVER_CHOICE_MAGIC "010 1 header.jpg\n", COVER_CHOICE_MAGIC "10  1 header.jpg\n", COVER_CHOICE_MAGIC "4294967296 1 header.jpg\n",
                             COVER_CHOICE_MAGIC "10 1 header.jpg extra\n"};
    for (unsigned i = 0; i < sizeof(damaged) / sizeof(damaged[0]); ++i)
        CHECK(cover_choice_decode(damaged[i], strlen(damaged[i]), out, 4, &n) == -1, 50 + (int)i);
    CHECK(!cover_choice_decode(COVER_CHOICE_MAGIC, 8, out, 4, &n) && !n, 60);                /* empty table */
    return 0;
}
static int store(const char *dir)
{
    CoverChoice c = make(440, COVER_SOURCE_SGDB, GRID), got;
    CHECK(cover_choice_get(dir, 440, &got) == 1, 100);
    CHECK(!cover_choice_put(dir, &c) && !cover_choice_get(dir, 440, &got) && !strcmp(got.ref, GRID), 101);
    char path[1200]; snprintf(path, sizeof(path), "%s/%s", dir, COVER_CHOICE_FILE);
    struct stat st; CHECK(!stat(path, &st) && (st.st_mode & 0777) == 0600, 102);
    CoverChoice d = make(220, COVER_SOURCE_STEAM, "header.jpg");
    CHECK(!cover_choice_put(dir, &d), 103);
    d.source = COVER_SOURCE_STEAM; snprintf(d.ref, sizeof(d.ref), "capsule_616x353.jpg");
    CHECK(!cover_choice_put(dir, &d), 104);                                                   /* replaces */
    cover_choice_reset();                                                                     /* a new start reads the file */
    CHECK(!cover_choice_get(dir, 220, &got) && !strcmp(got.ref, "capsule_616x353.jpg") && !cover_choice_get(dir, 440, &got), 105);
    CoverChoice bad = make(7, COVER_SOURCE_SGDB, "https://evil.example/grid/x.png");
    CHECK(cover_choice_put(dir, &bad) == -1 && errno == EINVAL, 106);
    CHECK(!cover_choice_remove(dir, 440) && cover_choice_get(dir, 440, &got) == 1 && !cover_choice_remove(dir, 440), 107);
    /* A damaged file reads as "no choices"; the next write replaces it. */
    cover_choice_reset();
    FILE *f = fopen(path, "wb"); CHECK(f, 108); fputs("PS5CCH1\nnot a line\n", f); fclose(f);
    CHECK(cover_choice_get(dir, 220, &got) == 1 && !cover_choice_put(dir, &c), 109);
    cover_choice_reset();
    CHECK(!cover_choice_get(dir, 440, &got) && cover_choice_get(dir, 220, &got) == 1, 110);
    /* Review: an unreadable file (EPERM: mode 0644) is not "no choices": get/put fail and the file stays as it was. */
    cover_choice_reset();
    CHECK(!chmod(path, 0644), 117);
    CHECK(cover_choice_get(dir, 440, &got) == -1 && cover_choice_put(dir, &d) == -1, 118);
    CHECK(!stat(path, &st) && (st.st_mode & 0777) == 0644, 119);
    CHECK(!chmod(path, 0600) && !cover_choice_get(dir, 440, &got) && cover_choice_get(dir, 220, &got) == 1, 120);
    /* Logout: file and table gone. */
    CHECK(!cover_choice_clear(dir) && stat(path, &st) == -1 && cover_choice_get(dir, 440, &got) == 1, 111);
    CHECK(!cover_choice_clear(dir), 112);
    /* The table holds COVER_CHOICE_MAX games. */
    for (uint32_t i = 1; i <= COVER_CHOICE_MAX; ++i) { CoverChoice e = make(i * 3u, COVER_SOURCE_STEAM, "library_600x900.jpg"); CHECK(!cover_choice_put(dir, &e), 113); }
    CoverChoice over = make(1, COVER_SOURCE_STEAM, "header.jpg");
    CHECK(cover_choice_put(dir, &over) == -1 && errno == ENOSPC && cover_choice_get(dir, 1, &got) == 1, 114);
    cover_choice_reset();
    CHECK(!cover_choice_get(dir, 3u * COVER_CHOICE_MAX, &got), 115);
    CHECK(!cover_choice_clear(dir), 116);
    cover_choice_reset();
    return 0;
}
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    int rc = codec();
    if (!rc) rc = store(argv[1]);
    MemoryStats m; memory_stats(&m);
    if (!rc && m.current) { fprintf(stderr, "managed memory left: %llu\n", (unsigned long long)m.current); rc = 99; }
    if (!rc) puts("{\"cover_choice\":true}");
    return rc;
}
