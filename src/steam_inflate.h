/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_INFLATE_H
#define PS5PCGL_STEAM_INFLATE_H
#include <stddef.h>
int steam_gunzip(const unsigned char *in,size_t size,unsigned char *out,size_t expected);
#endif
