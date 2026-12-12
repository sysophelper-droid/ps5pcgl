/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_INPUT_KEYBOARD_H
#define PS5PCGL_INPUT_KEYBOARD_H
#include <stddef.h>
#include <stdint.h>
/* USB keyboard in the application's text fields (docs/TEXT_INPUT.md). The system's libSceKeyboard is loaded as a system
 * module and its functions looked up (as prospero-win's pw_hid_ps5 does for item 55a); a missing module, symbol or
 * keyboard leaves the application as it was. The mapping (USB HID usages -> characters) is pure and tested on the host:
 * US layout, Polish letters with the right Alt (Polish programmer's), Shift, Caps Lock, key repeat.
 * Nothing typed is logged: input.raw carries only the KBD_DIAG_* codes below. */
#define KBD_KEYS 16u              /* HID usages per state */
#define KBD_STATE_BYTES 96u       /* sceKeyboardReadState record */
#define KBD_EVENTS 24u            /* events per poll */
#define KBD_REPEAT_DELAY_MS 450u
#define KBD_REPEAT_RATE_MS 50u
#define KBD_RETRY_MS 2000u        /* open again (plugged in later, after a failure) */
#define KBD_LAYOUT_DUMPS 3u
/* Events. KBD_CHAR carries one UTF-8 character in text. */
enum { KBD_NONE, KBD_CHAR, KBD_ENTER, KBD_ESCAPE, KBD_BACKSPACE, KBD_DELETE, KBD_LEFT, KBD_RIGHT, KBD_HOME, KBD_END, KBD_UP,
       KBD_DOWN, KBD_TAB };
typedef struct { uint8_t kind; char text[5]; } KbdEvent;
/* HID boot-report modifier bits. */
enum { KBD_MOD_LCTRL=1, KBD_MOD_LSHIFT=2, KBD_MOD_LALT=4, KBD_MOD_LGUI=8, KBD_MOD_RCTRL=16, KBD_MOD_RSHIFT=32, KBD_MOD_RALT=64,
       KBD_MOD_RGUI=128 };
typedef struct { int connected; uint8_t modifiers; uint16_t keys[KBD_KEYS]; } KbdReport;
typedef struct { uint16_t held[KBD_KEYS]; uint8_t caps; uint16_t repeat_usage; uint64_t repeat_at; } KbdTracker;
/* Layout of the 96-byte state: u64 timestamp; 8 bytes; u8 connected (+3); s32 key count; u32 locks; u32 modifiers;
 * u16 usages[16]; 32 reserved. Returns 1 connected, 0 not; *count (optional) the raw key count field. */
int kbd_parse_state(const uint8_t *state, KbdReport *out, int32_t *count);
/* One key: 1 and *out filled, or 0 (no event: modifiers, Caps Lock, Ctrl/GUI shortcuts, unknown usages). */
int kbd_map(uint16_t usage, uint8_t modifiers, int caps, KbdEvent *out);
/* Key presses since the last report, and the repeat of the last pressed key (characters, Backspace, Delete, arrows). */
unsigned kbd_feed(KbdTracker *tracker, const KbdReport *report, uint64_t now_ms, KbdEvent *out, unsigned capacity);
void kbd_wipe(KbdEvent *events, unsigned count);

/* input.raw result codes of the keyboard (error = value; never keys or characters). */
enum {
    KBD_DIAG_MODULE = 20,      /* sceSysmoduleLoadModule(libSceKeyboard): error = status (once) */
    KBD_DIAG_SYMBOLS = 21,     /* functions found: error bit 1 Init, 2 Open, 4 ReadState, 8 Close (once) */
    KBD_DIAG_INIT = 22,        /* sceKeyboardInit: error = status (once) */
    KBD_DIAG_OPENED = 23,      /* sceKeyboardOpen: error = handle */
    KBD_DIAG_OPEN_FAILED = 24, /* sceKeyboardOpen: error = status (when it changes) */
    KBD_DIAG_CONNECTED = 25,
    KBD_DIAG_DISCONNECTED = 26,
    KBD_DIAG_READ_FAILED = 27, /* sceKeyboardReadState: error = status; the handle is closed and opened again later */
    KBD_DIAG_RELEASED = 28,    /* handle closed: error 1 game start, 2 user change, 3 end */
    KBD_DIAG_LAYOUT = 29,      /* first states with keys: error = raw key count field (layout check, KBD_LAYOUT_DUMPS times) */
    KBD_DIAG_UNAVAILABLE = 30  /* no module or functions: the keyboard stays off this run */
};
typedef struct {
    int (*init)(void);
    int (*open)(int32_t user, int32_t type, int32_t index, void *param);
    int (*read_state)(int32_t handle, void *state);
    int (*close)(int32_t handle);
} KbdOps;
typedef struct {
    KbdOps ops;
    int resolved, available, initialized, connected, handle, user, last_open_error, layout_dumps;
    uint64_t retry_at;
    KbdTracker tracker;
} KbdContext;
/* Loads libSceKeyboard as a system module before the Lapy /data grant changes the title's credentials (after it the
 * console refuses the load with 0x80020063 — PS5 2026-10-30, the same as prospero-win's pw_hid_ps5_preload). main()
 * calls it first; later opens only look up the module's handle. */
void kbd_preload(void);
void kbd_init(KbdContext *keyboard);
/* Tests: functions instead of the system's (available = all present). */
void kbd_set_ops(KbdContext *keyboard, const KbdOps *ops);
/* One poll: user = the foreground user (-1 none); enabled 0 closes the handle (a game is starting). Returns events. */
unsigned kbd_poll(KbdContext *keyboard, int user, int enabled, uint64_t now_ms, KbdEvent *out, unsigned capacity);
void kbd_close(KbdContext *keyboard);
#endif
