/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host test of the RADV wsi/videoout takeover rules (RADV 0003/0005/0007/0014/0015 with their ways back),
 * ASan/UBSan. Like the other tests/ harnesses it has no Module line: scripts/modules_map.py maps src/, console/
 * and pe_helpers/ only. */
/* Built against src/vulkan/wsi/wsi_common_videoout_takeover.h of PS5_Mesa with RADV patches 0001-0015 applied
 * (cc -std=c11 -Wall -Wextra -Wpedantic -Werror -I<wsi dir> test_videoout_takeover.c). Every rule with every
 * way back: RADV_PS5_HIDDEN_SWAPCHAIN=0 (no WSI_VIDEOOUT_RULE_HIDDEN) and RADV_PS5_MOVIE_TAKEOVER=0 (no
 * WSI_VIDEOOUT_RULE_MOVIE). Window sizes and games as the peers' logs showed them (PC5 #290, #365, #288, #262). */
#include "wsi_common_videoout_takeover.h"

#include <stdio.h>

static int failures;
#define CHECK(cond, what) do { if (!(cond)) { fprintf(stderr, "test_videoout_takeover:%d: %s\n", __LINE__, what); failures++; } } while (0)
#define MS UINT64_C(1000000)

static struct wsi_videoout_window win(uint64_t age, uint32_t w, uint32_t h, int presented, uint64_t ms)
{ struct wsi_videoout_window x = { age, w, h, presented != 0, ms * MS, false }; return x; }
/* A newer, smaller window's picture that took the display from a game standing still (a movie's). */
static struct wsi_videoout_window movie(uint64_t age, uint32_t w, uint32_t h, uint64_t ms)
{ struct wsi_videoout_window x = { age, w, h, true, ms * MS, true }; return x; }
static enum wsi_videoout_takeover take(struct wsi_videoout_window owner, struct wsi_videoout_window chain, uint64_t now_ms, unsigned rules)
{ return wsi_videoout_takeover_rules(&owner, false, &chain, now_ms * MS, rules); }

#define ALL WSI_VIDEOOUT_RULES_ALL
#define HIDDEN_ONLY WSI_VIDEOOUT_RULE_HIDDEN          /* RADV_PS5_MOVIE_TAKEOVER=0 */
#define NONE 0u                                       /* RADV_PS5_HIDDEN_SWAPCHAIN=0 (and with it the movie's) */
#define MOVIE_ONLY WSI_VIDEOOUT_RULE_MOVIE            /* the movie's rule without the hidden one is none */

int main(void)
{
    const unsigned every[] = { ALL, HIDDEN_ONLY, NONE, MOVIE_ONLY };
    CHECK(WSI_VIDEOOUT_RULES_ALL == (WSI_VIDEOOUT_RULE_HIDDEN | WSI_VIDEOOUT_RULE_MOVIE), "all rules");
    CHECK(WSI_VIDEOOUT_RULE_HIDDEN != WSI_VIDEOOUT_RULE_MOVIE && WSI_VIDEOOUT_RULE_HIDDEN && WSI_VIDEOOUT_RULE_MOVIE, "two bits");

    /* Rules of 0003/0005/0007 hold whatever the switches. */
    for (unsigned i = 0; i < sizeof every / sizeof every[0]; i++) {
        const unsigned r = every[i];
        struct wsi_videoout_window none = win(9, 640, 480, 0, 0), owner = win(1, 640, 480, 1, 1000);
        CHECK(wsi_videoout_takeover_rules(NULL, false, &none, 0, r) == WSI_VIDEOOUT_FREE, "nothing has the display");
        CHECK(wsi_videoout_takeover_rules(&owner, true, &none, 1000 * MS, r) == WSI_VIDEOOUT_FREE, "its oldSwapchain");
        CHECK(take(win(1, 10, 10, 0, 0), win(2, 640, 480, 0, 0), 10, r) == WSI_VIDEOOUT_FREE, "owner never presented");
        CHECK(take(win(1, 1920, 1080, 1, 1000), win(2, 1920, 1080, 0, 0), 1000, r) == WSI_VIDEOOUT_NEWER, "Clickteam menu window");
        CHECK(take(win(1, 640, 480, 1, 1000), win(2, 1920, 1080, 0, 0), 1000, r) == WSI_VIDEOOUT_NEWER, "a larger newer window");
        CHECK(take(win(2, 1920, 1080, 1, 1000), win(1, 1920, 1080, 0, 0), 1100, r) == WSI_VIDEOOUT_REFUSED, "older waits");
        CHECK(take(win(2, 1920, 1080, 1, 1000), win(1, 1920, 1080, 0, 0), 1500, r) == WSI_VIDEOOUT_STALE, "owner stopped");
        CHECK(take(win(2, 1920, 1080, 1, 1000), win(1, 1920, 1080, 0, 0), 1499, r) == WSI_VIDEOOUT_REFUSED, "not before 0.5 s");
        CHECK(take(win(2, 3840, 2160, 1, 1000), win(1, 2560, 1080, 0, 0), 1040, r) == WSI_VIDEOOUT_REFUSED, "Ruined King, 4K presents");
        CHECK(take(win(2, 3840, 2160, 1, 1000), win(1, 2560, 1080, 0, 0), 1500, r) == WSI_VIDEOOUT_STALE, "Ruined King, 4K left");
        CHECK(take(win(2, 3840, 2160, 1, 1000), win(1, 113, 2, 0, 0), 9000, r) == WSI_VIDEOOUT_REFUSED, "older helper strip");
        CHECK(take(win(1, 800, 600, 1, 1000), win(2, 111, 1, 0, 0), 9000, r) == WSI_VIDEOOUT_REFUSED, "111x1 strip");
        CHECK(take(win(1, 1920, 1058, 1, 1000), win(2, 113, 2, 0, 0), 9000, r) == WSI_VIDEOOUT_REFUSED, "113x2 strip");
        CHECK(take(win(1, 320, 200, 1, 1000), win(2, 10, 10, 0, 0), 9000, r) == WSI_VIDEOOUT_REFUSED, "10x10 probe");
        CHECK(take(win(2, 1280, 720, 1, 1000), win(1, 1920, 1080, 0, 0), 1000, r) == WSI_VIDEOOUT_REFUSED,
              "older larger window vs a plain smaller owner");
    }
    CHECK(wsi_videoout_window_sized(320, 200) && !wsi_videoout_window_sized(319, 200) && !wsi_videoout_window_sized(320, 199),
          "a window's picture is 320x200 or more");

    /* RADV 0014 (hidden): Blade & Sword, Ys (634x448 beside 640x480), RTK XI (1914x1048 beside 1680x1050). */
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 1000, ALL) == WSI_VIDEOOUT_HIDDEN, "Ys movie window hidden");
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 1499, ALL) == WSI_VIDEOOUT_HIDDEN, "hidden up to 0.5 s");
    CHECK(take(win(1, 1680, 1050, 1, 1000), win(2, 1914, 1048, 0, 0), 1000, ALL) == WSI_VIDEOOUT_HIDDEN, "RTK XI shorter window");
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 640, 460, 0, 0), 1000, ALL) == WSI_VIDEOOUT_HIDDEN, "smaller in one direction");
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 1000, HIDDEN_ONLY) == WSI_VIDEOOUT_HIDDEN, "0014 alone");
    /* its way back: refused, as 0003-0012 did */
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 1000, NONE) == WSI_VIDEOOUT_REFUSED, "HIDDEN_SWAPCHAIN=0");
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 5000, NONE) == WSI_VIDEOOUT_REFUSED, "HIDDEN_SWAPCHAIN=0 stale");
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 5000, MOVIE_ONLY) == WSI_VIDEOOUT_REFUSED, "movie needs hidden");
    /* an older smaller window is never hidden */
    CHECK(take(win(2, 640, 480, 1, 1000), win(1, 634, 448, 0, 0), 1000, ALL) == WSI_VIDEOOUT_REFUSED, "older smaller refused");
    CHECK(take(win(2, 640, 480, 1, 1000), win(1, 634, 448, 0, 0), 1600, ALL) == WSI_VIDEOOUT_STALE, "older smaller, owner left");

    /* RADV 0015 (movie): RTK XI's game stands still while the movie plays: the movie takes the display ... */
    CHECK(take(win(1, 1920, 1080, 1, 1000), win(2, 1914, 1048, 0, 0), 1500, ALL) == WSI_VIDEOOUT_STALE, "RTK XI movie takes it");
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 5000, ALL) == WSI_VIDEOOUT_STALE, "Ys movie takes it");
    /* ... and the game's own window takes it back as soon as it draws again */
    CHECK(take(movie(2, 1914, 1048, 1000), win(1, 1920, 1080, 0, 0), 1000, ALL) == WSI_VIDEOOUT_BACK, "RTK XI back");
    CHECK(take(movie(2, 634, 448, 1000), win(1, 640, 480, 0, 0), 1000, ALL) == WSI_VIDEOOUT_BACK, "Blade & Sword back");
    CHECK(take(movie(2, 634, 448, 1000), win(1, 640, 480, 0, 0), 1600, ALL) == WSI_VIDEOOUT_STALE, "movie stopped too");
    CHECK(take(movie(2, 1914, 1048, 1000), win(1, 640, 480, 0, 0), 1000, ALL) == WSI_VIDEOOUT_REFUSED, "older smaller vs movie");
    CHECK(take(movie(2, 1914, 1048, 1000), win(3, 1920, 1080, 0, 0), 1000, ALL) == WSI_VIDEOOUT_NEWER, "newer larger vs movie");
    CHECK(take(movie(2, 1914, 1048, 1000), win(3, 800, 600, 0, 0), 1000, ALL) == WSI_VIDEOOUT_HIDDEN, "newer smaller vs movie");
    /* BACK needs the older window larger than the movie's in a direction; the same size waits; its oldSwapchain is free */
    CHECK(take(movie(2, 1914, 1048, 1000), win(1, 1914, 1048, 0, 0), 1000, ALL) == WSI_VIDEOOUT_REFUSED, "same size: no BACK");
    CHECK(take(movie(2, 634, 448, 1000), win(1, 634, 480, 0, 0), 1000, ALL) == WSI_VIDEOOUT_BACK, "taller only: BACK");
    { struct wsi_videoout_window mo = movie(2, 634, 448, 1000), c = win(2, 634, 448, 0, 0);
      CHECK(wsi_videoout_takeover_rules(&mo, true, &c, 1000 * MS, ALL) == WSI_VIDEOOUT_FREE, "movie replaces its own"); }
    /* an inside owner is not stale before 0.5 s whatever the rules; HIDDEN_ONLY keeps a stale owner's newer smaller hidden */
    CHECK(take(win(1, 640, 480, 1, 1000), win(2, 634, 448, 0, 0), 5000, HIDDEN_ONLY) == WSI_VIDEOOUT_HIDDEN, "Ys, MOVIE_TAKEOVER=0");
    /* its way back: hidden stays hidden, no BACK */
    CHECK(take(win(1, 1920, 1080, 1, 1000), win(2, 1914, 1048, 0, 0), 1500, HIDDEN_ONLY) == WSI_VIDEOOUT_HIDDEN, "MOVIE_TAKEOVER=0");
    CHECK(take(movie(2, 1914, 1048, 1000), win(1, 1920, 1080, 0, 0), 1000, HIDDEN_ONLY) == WSI_VIDEOOUT_REFUSED, "no BACK");
    CHECK(take(movie(2, 1914, 1048, 1000), win(1, 1920, 1080, 0, 0), 1000, NONE) == WSI_VIDEOOUT_REFUSED, "no BACK at all");
    CHECK(take(movie(2, 1914, 1048, 1000), win(1, 1920, 1080, 0, 0), 1000, MOVIE_ONLY) == WSI_VIDEOOUT_REFUSED, "BACK needs hidden");

    /* The owner's staleness that makes a never-shown swapchain out of date (videoout_hidden_out_of_date_locked). */
    struct wsi_videoout_window o = win(1, 1920, 1080, 1, 1000), never = win(1, 1920, 1080, 0, 0);
    CHECK(!wsi_videoout_owner_stale(&o, 1499 * MS) && wsi_videoout_owner_stale(&o, 1500 * MS), "stale at 0.5 s");
    CHECK(!wsi_videoout_owner_stale(&never, 9000 * MS) && !wsi_videoout_owner_stale(NULL, 9000 * MS), "never presented, none");
    CHECK(WSI_VIDEOOUT_STALE_NS == UINT64_C(500000000), "half a second");

    /* wsi_videoout_takeover keeps PC5's signature, every rule in force. */
    struct wsi_videoout_window g = win(1, 640, 480, 1, 1000), m = win(2, 634, 448, 0, 0);
    CHECK(wsi_videoout_takeover(&g, false, &m, 1000 * MS) == WSI_VIDEOOUT_HIDDEN
          && wsi_videoout_takeover(&g, false, &m, 1500 * MS) == WSI_VIDEOOUT_STALE, "default = all rules");

    if (failures) return 1;
    puts("test_videoout_takeover: ok");
    return 0;
}
