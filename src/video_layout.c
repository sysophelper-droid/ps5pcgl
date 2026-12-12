/*
 * Module(platform): VideoOut tiled surface layout (from SDL_ps5tilemap) | Układ kafelkowy powierzchni VideoOut (z SDL_ps5tilemap)
 * Altered from SDL_ps5tilemap.c (not the original SDL implementation).
 * Copyright (C) 2026 John Tornblom <john.tornblom@gmail.com>
 *
 * This software is provided 'as-is', without any express or implied warranty.
 * In no event will the authors be held liable for any damages arising from
 * the use of this software.
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 * 1. The origin of this software must not be misrepresented; you must not claim
 *    that you wrote the original software. An acknowledgment would be appreciated.
 * 2. Altered source versions must be plainly marked as such, and must not be
 *    misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 */
#include "video_layout.h"

static unsigned tile_offset(unsigned x, unsigned y)
{
    return ((x & 3u) | ((y & 7u) << 2) | ((x & 4u) << 3) |
            ((((x >> 3) ^ (y >> 3)) & 1u) << 6) |
            ((((x >> 4) ^ (y >> 4)) & 1u) << 7) |
            ((((x >> 6) ^ (y >> 5)) & 1u) << 8) |
            ((((x >> 5) ^ (y >> 6)) & 1u) << 9) |
            ((y & 8u) << 7) | ((x & 16u) << 7) | ((y & 64u) << 6) |
            ((x & 64u) << 7) | ((x & 128u) << 7) | ((x & 256u) << 7));
}

size_t video_pixel_offset(unsigned x, unsigned y, unsigned width)
{
    return (size_t)(x / 512) * 65536 + (size_t)(y / 128) * (128 * width) +
           (tile_offset(x % 512, 0) ^ tile_offset(0, y % 128));
}

size_t video_buffer_size(unsigned width, unsigned height)
{
    if (!width || !height)
        return 0;
    return ((size_t)((height - 1) / 128) * (128 * width) +
            (size_t)((width - 1) / 512) * 65536 + 65536) * sizeof(uint32_t);
}

void video_swizzle(uint32_t *tiled, const uint32_t *linear, unsigned width, unsigned height)
{
    /* Tile addressing is separable. Compute the 512 column permutations once,
     * rather than repeating every bit operation for all two million pixels. */
    unsigned columns[512];for(unsigned x=0;x<512;++x)columns[x]=tile_offset(x,0);
    for(unsigned y=0;y<height;++y){
        size_t row=(size_t)(y/128)*(128*width);unsigned ty=tile_offset(0,y%128);
        const uint32_t *source=linear+(size_t)y*width;
        for(unsigned block=0;block<width;block+=512){
            unsigned n=width-block;if(n>512)n=512;
            uint32_t *dest=tiled+row+(size_t)(block/512)*65536;
            for(unsigned x=0;x<n;++x)dest[columns[x]^ty]=source[block+x];
        }
    }
}
