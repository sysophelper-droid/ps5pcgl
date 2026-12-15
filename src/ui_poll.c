/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Order of one UI 2.0 poll: pad, sync gate, keyboard, navigation, draw resync, present | Kolejność jednego obiegu UI 2.0: pad, bramka synchronizacji, klawiatura, nawigacja, synchronizacja przed rysowaniem, prezentacja */
#include "ui_poll.h"

#include <stddef.h>

enum { POLL_IDLE = 0, POLL_ACT = 1, POLL_DRAW = 2 };   /* = UI_SYNC_* (ui_bridge.h; no link dependency here) */

static int due(const UiPollOps *o, int act) { return o->due && o->due(o->context, act); }
static unsigned sync(const UiPollOps *o) { return o->sync ? o->sync(o->context) : 0; }

UiPollResult ui_poll_input(const UiPollOps *o, int ui2)
{
    UiPollResult r = {0, 0, 0};
    if (!o) return r;
    if (o->pad) o->pad(o->context);
    if (ui2) {
        if (o->request) o->request(o->context, 1);
        /* The idle gate is checked first; active input syncs even when the gate says idle. */
        if (due(o, POLL_IDLE) || (o->active && o->active(o->context))) r.syncs += sync(o);
    }
    r.typed = o->keys ? o->keys(o->context) : 0;
    if (r.typed) {
        if (ui2 && due(o, POLL_ACT)) r.syncs += sync(o);
        if (o->type) o->type(o->context);
        r.dirty = 1;
    }
    if (o->nav && o->nav(o->context)) r.dirty = 1;
    return r;
}

unsigned ui_poll_draw(const UiPollOps *o)
{
    unsigned syncs = 0;
    if (!o) return 0;
    if (o->request) o->request(o->context, 1);
    if (due(o, POLL_DRAW)) syncs = sync(o); else if (o->refresh) o->refresh(o->context);
    if (o->request) o->request(o->context, 0);
    return syncs;
}

void ui_poll_frame_done(const UiPollOps *o, int drawn, int recorded, int retry)
{
    if (o && o->shown && drawn && !retry) o->shown(o->context, recorded && drawn);
}
