/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_COVER_IMAGE_H
#define PS5PCGL_COVER_IMAGE_H
#include <stddef.h>
#include <stdint.h>
#define COVER_WIDTH 180
#define COVER_HEIGHT 270
#define COVER_PIXELS (COVER_WIDTH*COVER_HEIGHT)
#define COVER_MAX_BYTES (1024*1024)
#define COVER_CACHE_SLOTS 12
/* Full-quality Steam artwork (docs/GAME_COVERS.md "Okładki w pełnej jakości"). */
#define COVER_DETAIL_WIDTH 420      /* UI_COVER_DETAIL_W x H: details screen (also the disk-cached master) */
#define COVER_DETAIL_HEIGHT 630
#define COVER_CAROUSEL_WIDTH 300    /* UI_COVER_CAROUSEL_W x H: Start carousel (derived from the master) */
#define COVER_CAROUSEL_HEIGHT 450
#define COVER_HERO_WIDTH 960        /* library_hero.jpg (1920x620) at half size: details background */
#define COVER_HERO_HEIGHT 310
#define COVER_LARGE_MAX_BYTES (2*1024*1024)
#define COVER_CHOICE_MAX_BYTES (4*1024*1024)   /* a cover the player chose (Steam asset / SteamGridDB grid) */
enum { COVER_KIND_THUMB=0, COVER_KIND_DETAIL=1, COVER_KIND_CAROUSEL=2, COVER_KIND_HERO=3, COVER_KIND_COUNT };
enum { COVER_NONE,COVER_LOADING,COVER_READY,COVER_UNAVAILABLE };
typedef struct {uint32_t appid,revision;int state;uint32_t pixels[COVER_PIXELS];} CoverView;
enum {COVER_IMAGE_OK,COVER_IMAGE_FORMAT,COVER_IMAGE_HEADER,COVER_IMAGE_DIMENSIONS,
      COVER_IMAGE_DECODE,COVER_IMAGE_MEMORY};
/* detail identifies a fixed stb error string, never image bytes or a URL. */
typedef struct {int reason,format,width,height;uint32_t detail;} CoverDecodeInfo;
/* JPEG/PNG only; caller owns output. Bounded allocator; simultaneous decodes are serialized. */
void cover_image_stats(uint32_t *peak,uint32_t *maximum_us,uint32_t *decoded,uint32_t *failed);
/* 180x270 thumbnail (COVER_KIND_THUMB). */
int cover_image_decode(const unsigned char *bytes,size_t size,uint32_t *output);
int cover_image_decode_info(const unsigned char *bytes,size_t size,uint32_t *output,CoverDecodeInfo *info);
/* width/height of a kind (THUMB = COVER_WIDTH x COVER_HEIGHT). 0 or -1 for an invalid kind. */
int cover_kind_size(int kind,unsigned *width,unsigned *height);
/* Decode JPEG/PNG and resample to the kind's size, fitted (never cropped) and letterboxed on
 * 0x172638 (alpha composited first). THUMB/DETAIL/CAROUSEL: portrait capsule, <= 1200x1800,
 * height 1..3x width; HERO: landscape, <= 1920x1080, width >= 2x height. Input limit:
 * COVER_MAX_BYTES (THUMB) or COVER_LARGE_MAX_BYTES. Shrinking uses an exact area (box)
 * filter, enlarging bilinear. Output 0x00RRGGBB, width x height of the kind. 0 or -1 (info). */
int cover_image_decode_kind(const unsigned char *bytes,size_t size,int kind,uint32_t *out,CoverDecodeInfo *info);
/* Same for a cover the player chose (docs/GAME_COVERS.md "Własna okładka"): any of THUMB/DETAIL/CAROUSEL/HERO,
 * input up to COVER_CHOICE_MAX_BYTES, any orientation up to 1920x1920 with sides at most 4:1, always fitted
 * whole and letterboxed (a landscape header becomes a band in the portrait frame). */
int cover_image_decode_any(const unsigned char *bytes,size_t size,int kind,uint32_t *out,CoverDecodeInfo *info);
/* Area/bilinear resample of opaque 0x00RRGGBB pixels (no letterbox: dst gets exactly dw x dh,
 * sizes 1..4096). Managed scratch of a few rows. 0 or -1 (EINVAL, ENOMEM). */
int cover_image_resample(const uint32_t *src,unsigned sw,unsigned sh,uint32_t *dst,unsigned dw,unsigned dh);
#endif
