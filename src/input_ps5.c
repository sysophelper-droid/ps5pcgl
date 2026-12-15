/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(platform): DualSense input through scePad mapped to navigation buttons | Wejście DualSense przez scePad mapowane na przyciski nawigacji
 * Adapted public Pad ABI / initialization from SDL's PS5 backend (zlib).
 * See THIRD_PARTY.md and assets/SDL-LICENSE.txt. No names or user IDs are logged.
 */
#include "input_ps5.h"
#include "diagnostics.h"
#include <stddef.h>
#include <string.h>

typedef struct { uint16_t x,y; uint8_t finger,pad[3]; } PadTouch;
typedef struct {
    uint32_t buttons;
    uint8_t lx,ly,rx,ry,l2,r2;
    uint16_t padding;
    float quat[4], velocity[3], acceleration[3];
    struct { uint8_t fingers,pad[3]; uint32_t reserved; PadTouch touch[2]; } touch;
    uint8_t connected;
    uint64_t timestamp;
    uint8_t extension[16],count,unknown[15];
} PadData;
_Static_assert(sizeof(PadData) == 120, "Pad ABI size");
_Static_assert(offsetof(PadData, connected) == 76, "Pad ABI connected offset");
_Static_assert(offsetof(PadData, timestamp) == 80, "Pad ABI timestamp offset");
int scePadInit(void);
int scePadOpen(int,int,int,void *);
int scePadGetHandle(int,int,int);
int scePadReadState(int,PadData *);
int scePadClose(int);
typedef struct { uint8_t r,g,b,reserved; } PadLightBar;   /* ScePadLightBarParam (fork patch 0005 uses the same) */
int scePadSetLightBar(int,const PadLightBar *);
int scePadResetLightBar(int);
int sceUserServiceInitialize(void *);
int sceUserServiceGetForegroundUser(int *);
int sceUserServiceTerminate(void);

/* raw scePad bit -> NAV_* bit. proven: verified on PS5 13.60 (task 20). */
static const struct { uint32_t raw, nav; uint8_t proven; } button_map[] = {
    {0x10u,NAV_UP,1},{0x40u,NAV_DOWN,1},{0x80u,NAV_LEFT,1},{0x20u,NAV_RIGHT,1},
    {0x4000u,NAV_ACCEPT,1},{0x2000u,NAV_BACK,1},
    {0x1000u,NAV_TRIANGLE,0},{0x8000u,NAV_SQUARE,0},{0x400u,NAV_L1,0},{0x800u,NAV_R1,0},
    {0x100u,NAV_L2,0},{0x200u,NAV_R2,0},{0x2u,NAV_L3,0},{0x4u,NAV_R3,0},
    {0x8u,NAV_OPTIONS,0},{0x1u,NAV_CREATE,0},{0x100000u,NAV_TOUCHPAD,0},
};
#define BUTTON_MAP_COUNT (sizeof(button_map)/sizeof(button_map[0]))

uint32_t pad_known_mask(void)
{
    uint32_t mask=0;
    for(unsigned i=0;i<BUTTON_MAP_COUNT;++i)mask|=button_map[i].raw;
    return mask;
}
uint32_t pad_proven_mask(void)
{
    uint32_t mask=0;
    for(unsigned i=0;i<BUTTON_MAP_COUNT;++i)if(button_map[i].proven)mask|=button_map[i].raw;
    return mask;
}
uint32_t pad_map_buttons(uint32_t raw, unsigned l2, unsigned r2, uint32_t *triggers)
{
    uint32_t out=0,t=triggers?*triggers:0;
    for(unsigned i=0;i<BUTTON_MAP_COUNT;++i)if(raw&button_map[i].raw)out|=button_map[i].nav;
    /* Analog triggers count as L2/R2 too (hysteresis), in case the digital
     * bits differ on this firmware; input.raw reports both separately. */
    if(l2>=PAD_TRIGGER_PRESS)t|=1u;else if(l2<=PAD_TRIGGER_RELEASE)t&=~1u;
    if(r2>=PAD_TRIGGER_PRESS)t|=2u;else if(r2<=PAD_TRIGGER_RELEASE)t&=~2u;
    if(t&1u)out|=NAV_L2;
    if(t&2u)out|=NAV_R2;
    if(triggers)*triggers=t;
    return out;
}

void pad_raw_observe(PadContext *p, uint32_t raw, unsigned l2, unsigned r2, unsigned rx, unsigned ry)
{
    if(!p)return;
    if(raw!=p->raw_last){
        p->raw_last=raw;
        if(p->raw_changes<PAD_RAW_EVENT_LIMIT)diag_emit(DIAG_INPUT_RAW,PAD_RAW_MASK,(int)(raw&0x7fffffffu));
        else if(p->raw_changes==PAD_RAW_EVENT_LIMIT)diag_emit(DIAG_INPUT_RAW,PAD_RAW_LIMIT,(int)p->raw_changes);
        if(p->raw_changes<=PAD_RAW_EVENT_LIMIT)++p->raw_changes;
    }
    if((raw|p->raw_union)!=p->raw_union){p->raw_union|=raw;diag_emit(DIAG_INPUT_RAW,PAD_RAW_UNION,(int)(p->raw_union&0x7fffffffu));}
    uint32_t unknown=raw&~pad_known_mask();
    if((unknown|p->raw_unknown)!=p->raw_unknown){p->raw_unknown|=unknown;diag_emit(DIAG_INPUT_RAW,PAD_RAW_UNKNOWN,(int)(p->raw_unknown&0x7fffffffu));}
    uint32_t analog=(l2>=PAD_TRIGGER_PRESS?1u:0u)|(r2>=PAD_TRIGGER_PRESS?2u:0u)|
        ((rx<64||rx>192||ry<64||ry>192)?4u:0u);
    if((analog|p->analog_seen)!=p->analog_seen){p->analog_seen|=analog;diag_emit(DIAG_INPUT_RAW,PAD_RAW_ANALOG,(int)p->analog_seen);}
}

static void drop_handle(PadContext *p)
{
    if (p->handle >= 0 && p->owned) (void)scePadClose(p->handle);
    p->handle = -1;
    p->owned = 0;
}

int pad_init(PadContext *p)
{
    memset(p,0,sizeof(*p));
    p->handle = p->user = -1;
    int rc = sceUserServiceInitialize(NULL);
    if (rc && (uint32_t)rc != 0x80960003u) {
        diag_emit(DIAG_INPUT_INIT_FAILED,rc,0); return -1;
    }
    p->service_owned = rc == 0;
    rc = scePadInit();
    if (rc) { diag_emit(DIAG_INPUT_INIT_FAILED,rc,0); return -1; }
    p->initialized = 1;
    return 0;
}

void pad_poll(PadContext *p, InputSample *s, uint64_t now)
{
    *s = (InputSample){0,128,128,0};
    if (!p->initialized) return;
    if (now >= p->user_check_at) {
        int user = -1;
        if (sceUserServiceGetForegroundUser(&user)) user = -1;
        p->user_check_at = now + 500;
        if (user != p->user) {
            drop_handle(p); p->user = user; p->retry_at = 0; p->triggers = 0;
            return; /* A user change is a disconnect/reconnect to the UI. */
        }
    }
    if (p->user == -1) return;
    if (p->handle < 0) {
        if (now < p->retry_at) return;
        p->retry_at = now + 500;
        int handle = scePadOpen(p->user,0,0,NULL);
        p->owned = handle >= 0;
        if ((uint32_t)handle == 0x80920004u) handle = scePadGetHandle(p->user,0,0);
        if (handle < 0) return;
        p->handle = handle;
    }
    PadData data = {0};
    int rc = scePadReadState(p->handle,&data);
    if (rc) {
        if (p->last_error != rc) diag_emit(DIAG_INPUT_READ_FAILED,rc,0);
        p->last_error = rc;
        drop_handle(p); p->retry_at = now + 500; p->triggers = 0; return;
    }
    p->last_error = 0;
    s->connected = !!data.connected;
    if (!s->connected) { p->triggers = 0; return; }
    s->x = data.lx; s->y = data.ly;
    p->rx = data.rx; p->ry = data.ry; p->l2 = data.l2; p->r2 = data.r2;
    s->buttons = pad_map_buttons(data.buttons,data.l2,data.r2,&p->triggers);
    pad_raw_observe(p,data.buttons,data.l2,data.r2,data.rx,data.ry);
}

void pad_close(PadContext *p)
{
    drop_handle(p);
    if (p->service_owned) (void)sceUserServiceTerminate();
    p->initialized = p->service_owned = 0;
}

/* docs/LIGHT_BAR.md: the light bar of the pad this app reads (pad_lightbar.c decides when); 0 or the SCE result, -1 no pad */
int pad_light_set(PadContext *p, uint32_t rgb)
{
    if (!p || p->handle < 0) return -1;
    const PadLightBar light = {(uint8_t)(rgb >> 16), (uint8_t)(rgb >> 8), (uint8_t)rgb, 0};
    return scePadSetLightBar(p->handle,&light);
}
int pad_light_reset(PadContext *p)
{
    if (!p || p->handle < 0) return -1;
    return scePadResetLightBar(p->handle);
}
