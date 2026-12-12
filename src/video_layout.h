/* SPDX-License-Identifier: Zlib */
#ifndef PS5PCGL_VIDEO_LAYOUT_H
#define PS5PCGL_VIDEO_LAYOUT_H
#include <stddef.h>
#include <stdint.h>

size_t video_buffer_size(unsigned width, unsigned height);
size_t video_pixel_offset(unsigned x, unsigned y, unsigned width);
void video_swizzle(uint32_t *tiled, const uint32_t *linear, unsigned width, unsigned height);
#endif
