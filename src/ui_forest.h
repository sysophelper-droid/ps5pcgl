/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_UI_FOREST_H
#define PS5PCGL_UI_FOREST_H
#include "draw_cpu.h"

/* Owned by the frame loop. No decoding inside draw recording or a texture lookup. */
typedef struct {
    uint32_t *pixels;
    int attempted;
    DrawCpuTextureLookup lookup;
    void *context;
} UiForest;

/* Switch on/off before recording the frame. Returns the texture id, or 0 for
 * the gradient fallback. Release at shutdown with UI_THEME_STEAM. */
uint32_t ui_forest_prepare(UiForest *forest, unsigned theme);
/* Add the forest to the frame's cover sources (CPU and Vulkan). */
void ui_forest_sources(UiForest *forest, DrawCpuSources *sources);
#endif
