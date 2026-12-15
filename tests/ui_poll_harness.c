/* SPDX-License-Identifier: GPL-3.0-or-later
 * ui_poll harness (tests/test_ui_poll.py): the order of one UI 2.0 poll and frame against fake steps, plus the real
 * navigation (a press is synced before nav_update consumes it). */
#include "ui_poll.h"
#include "navigation.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    char trace[512]; int due[3], active, keys, nav_dirty, shown, recorded;
    Navigation *nav; InputSample *sample; Navigation at_sync; int synced_real, active_real;
} Fake;
static void put(Fake *f, const char *s) { if (f->trace[0]) strncat(f->trace, ",", sizeof(f->trace) - strlen(f->trace) - 1); strncat(f->trace, s, sizeof(f->trace) - strlen(f->trace) - 1); }
static void f_pad(void *c) { put(c, "pad"); }
static void f_request(void *c, int store) { put(c, store ? "req" : "clamp"); }
static int f_due(void *c, int act) { Fake *f = c; char t[8]; snprintf(t, sizeof t, "due%d", act); put(f, t); return f->due[act]; }
static int f_active(void *c) { Fake *f = c; put(f, "active"); return f->nav ? (f->active_real = nav_sample_active(f->nav, f->sample)) : f->active; }
static unsigned f_sync(void *c) { Fake *f = c; put(f, "sync"); if (f->nav) { f->at_sync = *f->nav; f->synced_real = 1; } return 1; }
static void f_refresh(void *c) { put(c, "refresh"); }
static unsigned f_keys(void *c) { Fake *f = c; put(f, "keys"); return (unsigned)f->keys; }
static void f_type(void *c) { put(c, "type"); }
static int f_nav(void *c) { Fake *f = c; put(f, "nav"); return f->nav ? nav_update(f->nav, f->sample, 1000) : f->nav_dirty; }
static void f_shown(void *c, int recorded) { Fake *f = c; put(f, "shown"); ++f->shown; f->recorded = recorded; }

static UiPollOps ops(Fake *f)
{
    memset(f, 0, sizeof(*f));
    return (UiPollOps){f, f_pad, f_request, f_due, f_active, f_sync, f_refresh, f_keys, f_type, f_nav, f_shown};
}
static int fails;
#define EXPECT(cond, code) do { if (!(cond)) { fprintf(stderr, "check %d failed: %s\n", code, f.trace); ++fails; } } while (0)

int main(void)
{
    Fake f; UiPollOps o; UiPollResult r;
    o = ops(&f); r = ui_poll_input(&o, 1);   /* idle, nothing pressed: no sync */
    EXPECT(!strcmp(f.trace, "pad,req,due0,active,keys,nav") && !r.syncs && !r.dirty, 1);
    o = ops(&f); f.active = 1; f.nav_dirty = 1; r = ui_poll_input(&o, 1);   /* a press forces the sync before navigation */
    EXPECT(!strcmp(f.trace, "pad,req,due0,active,sync,keys,nav") && r.syncs == 1 && r.dirty, 2);
    o = ops(&f); f.due[0] = 1; r = ui_poll_input(&o, 1);   /* busy/deadline: sync without input */
    EXPECT(!strcmp(f.trace, "pad,req,due0,sync,keys,nav") && r.syncs == 1 && !r.dirty, 3);
    o = ops(&f); f.keys = 2; f.due[1] = 1; r = ui_poll_input(&o, 1);   /* typed keys sync (ACT) before they are applied */
    EXPECT(!strcmp(f.trace, "pad,req,due0,active,keys,due1,sync,type,nav") && r.syncs == 1 && r.dirty && r.typed == 2, 4);
    o = ops(&f); f.keys = 1; r = ui_poll_input(&o, 1);
    EXPECT(!strcmp(f.trace, "pad,req,due0,active,keys,due1,type,nav") && !r.syncs && r.dirty, 5);
    o = ops(&f); f.due[0] = f.active = f.keys = 1; r = ui_poll_input(&o, 0);   /* old renderer: no bridge at all */
    EXPECT(!strcmp(f.trace, "pad,keys,type,nav") && !r.syncs && r.dirty, 6);
    o = ops(&f); f.due[2] = 1; unsigned s = ui_poll_draw(&o);   /* draw: request, resync, then clamp from that model */
    EXPECT(!strcmp(f.trace, "req,due2,sync,clamp") && s == 1, 7);
    o = ops(&f); s = ui_poll_draw(&o);
    EXPECT(!strcmp(f.trace, "req,due2,refresh,clamp") && !s, 8);
    o = ops(&f); ui_poll_frame_done(&o, 1, 1, 0); EXPECT(f.shown == 1 && f.recorded == 1, 9);
    o = ops(&f); ui_poll_frame_done(&o, 1, 0, 0); EXPECT(f.shown == 1 && f.recorded == 0, 10);   /* draw-list errors still release */
    o = ops(&f); ui_poll_frame_done(&o, 1, 1, 1); EXPECT(!f.shown, 11);   /* retried present: not shown yet */
    o = ops(&f); ui_poll_frame_done(&o, 0, 0, 0); EXPECT(!f.shown, 12);   /* nothing rendered */
    o = ops(&f); EXPECT(!ui_poll_input(NULL, 1).syncs && !ui_poll_draw(NULL), 13); ui_poll_frame_done(NULL, 1, 1, 0);
    UiPollOps none = {0}; r = ui_poll_input(&none, 1); EXPECT(!r.syncs && !r.dirty && !ui_poll_draw(&none), 14);
    /* Real navigation: the press is detected (nav_sample_active) and the model synced while navigation has not yet
     * consumed it; nav_update consumes it afterwards. */
    Navigation nav; nav_init(&nav); nav_set_ui2(&nav, 1);
    InputSample idle = {0, 128, 128, 1}, press = {NAV_DOWN, 128, 128, 1};
    o = ops(&f); f.nav = &nav; f.sample = &idle; (void)ui_poll_input(&o, 1);
    EXPECT(!f.synced_real, 15);
    Navigation before = nav;
    o = ops(&f); f.nav = &nav; f.sample = &press; r = ui_poll_input(&o, 1);
    EXPECT(f.active_real && f.synced_real && !memcmp(&f.at_sync, &before, sizeof(before)) &&
           !strcmp(f.trace, "pad,req,due0,active,sync,keys,nav") && memcmp(&nav, &before, sizeof(before)), 16);
    printf("{\"ui_poll\":%s,\"fails\":%d}\n", fails ? "false" : "true", fails);
    return fails != 0;
}
