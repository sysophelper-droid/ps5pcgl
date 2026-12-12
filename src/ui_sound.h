/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_SOUND_H
#define PS5PCGL_UI_SOUND_H
/* Interface sounds (docs/UI_SOUNDS.md): a short tick when the cursor moves to another element and a two-tone click when a
 * tab changes (library L1/R1, game details "Informacje" | "Opis"). Both are synthesized here (no sound files, no third-party
 * samples): 48 kHz, 16-bit stereo, at most UI_SOUND_FRAMES_MAX frames. Settings "Dźwięki interfejsu" (ui-prefs.bin v6)
 * switches them on and off; the frame loop calls ui_sound_play only while they are on.
 *
 * Native app: one worker thread owns a sceAudioOut port (system user, main port, UI_SOUND_GRAIN frames per output),
 * opened at the first sound and kept until ui_sound_destroy; a new sound replaces the one still playing. Any failure
 * (init, open, output) turns the sounds off for this run and is reported once as ui.sound (fixed codes, never data).
 * Other builds (payload flavour, host tests): ui_sound_create returns a silent object, ui_sound_render still works. */
#include <stdint.h>
enum { UI_SOUND_NONE, UI_SOUND_MOVE, UI_SOUND_TAB, UI_SOUND_KIND_COUNT };
#define UI_SOUND_RATE 48000u
#define UI_SOUND_GRAIN 256u                 /* frames per sceAudioOutOutput call (~5.3 ms) */
#define UI_SOUND_FRAMES_MAX 4096u           /* the longest sound (~85 ms) */
/* ui.sound result codes (error = 0 or the negative SCE code) */
enum { UI_SOUND_D_OPENED = 1, UI_SOUND_D_INIT_FAILED, UI_SOUND_D_OPEN_FAILED, UI_SOUND_D_OUTPUT_FAILED, UI_SOUND_D_THREAD_FAILED };

typedef struct UiSound UiSound;
UiSound *ui_sound_create(void);
/* Queues a UI_SOUND_* (others ignored); never blocks the UI thread. */
void ui_sound_play(UiSound *sound, int kind);
/* Sounds played so far (tests; the native worker counts the ones it output). */
unsigned ui_sound_played(const UiSound *sound);
void ui_sound_destroy(UiSound *sound);
/* Frames of a sound (0 for UI_SOUND_NONE / unknown kinds). */
unsigned ui_sound_frames(int kind);
/* Writes frames [start, start+count) of a sound as interleaved stereo S16 (2*count samples); frames past its end are
 * silence. Returns the frames that still carried the sound. Pure: no state, no allocation. */
unsigned ui_sound_render(int kind, unsigned start, int16_t *out, unsigned count);
#endif
