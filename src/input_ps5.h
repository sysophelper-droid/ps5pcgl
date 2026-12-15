/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_INPUT_PS5_H
#define PS5PCGL_INPUT_PS5_H
#include "navigation.h"
/* DualSense through scePad (docs/UI_2.md section 2). Raw scePadReadState
 * bits are mapped to NAV_* buttons. Proven on firmware 13.60: d-pad,
 * cross 0x4000, circle 0x2000. Every other bit is PROVISIONAL (OpenOrbis
 * Pad.h values) until the input.raw console test confirms it. */
#define PAD_RAW_EVENT_LIMIT 256u /* input.raw "mask changed" events per run */
#define PAD_TRIGGER_PRESS 160u   /* analog L2/R2 value that also counts as a press */
#define PAD_TRIGGER_RELEASE 96u
/* input.raw result codes (error = value). No user data, only bit masks. */
enum {
    PAD_RAW_MASK = 1,     /* raw button mask changed: error = mask (first PAD_RAW_EVENT_LIMIT changes) */
    PAD_RAW_UNION = 2,    /* union of every raw bit seen grew: error = union */
    PAD_RAW_UNKNOWN = 3,  /* bits outside the map seen: error = those bits (union) */
    PAD_RAW_ANALOG = 4,   /* analog inputs seen: error bit 1 L2, 2 R2, 4 right stick */
    PAD_RAW_LIMIT = 5     /* PAD_RAW_EVENT_LIMIT reached: error = changes seen so far */
};
typedef struct {
    int handle, user, owned, initialized, service_owned, last_error;
    uint64_t retry_at, user_check_at;
    uint32_t raw_last, raw_union, raw_unknown, raw_changes, analog_seen, triggers;
    uint8_t rx, ry, l2, r2;      /* last sample: right stick, analog triggers (0..255) */
} PadContext;
int pad_init(PadContext *pad);
void pad_poll(PadContext *pad, InputSample *sample, uint64_t now_ms);
void pad_close(PadContext *pad);
/* Light bar of the pad's current handle (docs/LIGHT_BAR.md): 0x00RRGGBB / the system colour back. 0, the SCE result, -1 no handle. */
int pad_light_set(PadContext *pad, uint32_t rgb);
int pad_light_reset(PadContext *pad);
/* Pure mapping used by pad_poll: raw scePad mask -> NAV_* bits. triggers
 * keeps the analog L2/R2 hysteresis (bit 1 L2, bit 2 R2) between calls. */
uint32_t pad_map_buttons(uint32_t raw, unsigned l2, unsigned r2, uint32_t *triggers);
/* Raw bits the map understands (proven + provisional). */
uint32_t pad_known_mask(void);
/* Bits confirmed on PS5 13.60 (d-pad, cross, circle). */
uint32_t pad_proven_mask(void);
/* input.raw bookkeeping for one sample (called by pad_poll; exposed for tests). */
void pad_raw_observe(PadContext *pad, uint32_t raw, unsigned l2, unsigned r2, unsigned rx, unsigned ry);
#endif
