/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PLAYTIME_DISPLAY_H
#define PS5PCGL_PLAYTIME_DISPLAY_H
#include <stdint.h>
#define PLAYTIME_TEXT_BYTES 32
/* Total minutes for one AppID. Missing is never coerced to known zero. */
int playtime_display_format(int known,uint32_t minutes,char output[PLAYTIME_TEXT_BYTES]);
#endif
