/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Cached Christmas background for both draw backends | Tło świąteczne w pamięci dla obu rendererów */
#include "ui_forest.h"
#include "ui_theme.h"
#include "cover_image.h"
#include "memory_budget.h"
#include "../assets/forest_jpeg.h"

/* Above the cover cache range and below the reserved font handles. The
 * embedded art is pre-scaled to a hero texture and drawn edge to edge. */
#define FOREST_TEXTURE 0x00200000u

uint32_t ui_forest_prepare(UiForest *f, unsigned theme)
{
    if (theme != UI_THEME_CHRISTMAS) {
        if (f->pixels) memory_free(f->pixels);
        f->pixels = NULL;
        f->attempted = 0;
        return 0;
    }
    if (!f->attempted) {
        f->attempted = 1;
        f->pixels = memory_alloc(COVER_HERO_WIDTH * COVER_HERO_HEIGHT * sizeof(*f->pixels));
        if (f->pixels && cover_image_decode_kind(forest_jpeg, sizeof(forest_jpeg), COVER_KIND_HERO, f->pixels, NULL)) {
            memory_free(f->pixels);
            f->pixels = NULL;
        }
    }
    return f->pixels ? FOREST_TEXTURE : 0;
}

static int lookup(void *context, uint32_t id, DlTexture *out)
{
    UiForest *f = context;
    if (id != FOREST_TEXTURE) return f->lookup ? f->lookup(f->context, id, out) : -1;
    if (!f->pixels) return -1;
    *out = (DlTexture){f->pixels, COVER_HERO_WIDTH, COVER_HERO_HEIGHT, COVER_HERO_WIDTH * 4, DL_TEXTURE_XRGB32};
    return 0;
}

void ui_forest_sources(UiForest *f, DrawCpuSources *sources)
{
    if (!f->pixels || sources->lookup == lookup) return;
    f->lookup = sources->lookup;
    f->context = sources->context;
    sources->lookup = lookup;
    sources->context = f;
}
