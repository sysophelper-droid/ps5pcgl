/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Order of one UI 2.0 poll: pad, sync gate, keyboard, navigation, draw resync, present | Kolejność jednego obiegu UI 2.0: pad, bramka synchronizacji, klawiatura, nawigacja, synchronizacja przed rysowaniem, prezentacja */
#ifndef PS5PCGL_UI_POLL_H
#define PS5PCGL_UI_POLL_H

/* PEERS O7 (docs/GPU_RENDERER.md "Pętla UI przy bezczynności"). video_ps5.c drives the console loop through these
 * steps, so the order is host-tested (tests/test_ui_poll.py): the pad is read before the gate, active input
 * forces a model sync before navigation consumes it, and a draw always takes rows from a model synced for its
 * request. Every callback gets ops->context; NULL callbacks are skipped (due/active then count as 0). */
typedef struct UiPollOps {
    void *context;
    void (*pad)(void *context);                    /* pad_poll + network snapshot of this poll */
    void (*request)(void *context, int store);     /* ui_view_request: store 1 = the bridge request, 0 = clamp focus only */
    int (*due)(void *context, int act);            /* ui_bridge_sync_due(UI_SYNC_*) */
    int (*active)(void *context);                  /* nav_sample_active for this poll's sample */
    unsigned (*sync)(void *context);               /* ui_bridge_sync + menu rows; returns the number of syncs */
    void (*refresh)(void *context);                /* menu rows from the current model without a sync */
    unsigned (*keys)(void *context);               /* kbd_poll: keys typed this poll */
    void (*type)(void *context);                   /* apply and wipe the typed keys */
    int (*nav)(void *context);                     /* nav_update: 1 = dirty */
    void (*shown)(void *context, int recorded);    /* a drawn frame reached the display; recorded = error-free */
} UiPollOps;

typedef struct UiPollResult { int dirty; unsigned syncs, typed; } UiPollResult;

/* Input half of a poll. ui2 = 0 (old renderer): pad, keyboard and navigation only. */
UiPollResult ui_poll_input(const UiPollOps *ops, int ui2);
/* Before a UI 2.0 draw: resync when the request or inputs moved since the poll's sync, else refresh rows; then clamp
 * focus from that model. Returns the number of syncs. */
unsigned ui_poll_draw(const UiPollOps *ops);
/* After the frame: drawn = the screen was drawn and rendered (draw-list errors allowed), recorded = drawn without
 * errors, retry = the present is retried. Any drawn, non-retried frame releases the Cloud notice gate. */
void ui_poll_frame_done(const UiPollOps *ops, int drawn, int recorded, int retry);

#endif
