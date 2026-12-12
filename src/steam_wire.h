/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_WIRE_H
#define PS5PCGL_STEAM_WIRE_H
#include <stddef.h>
#include <stdint.h>
typedef struct {const unsigned char *data;size_t size;} SteamSlice;
typedef struct {unsigned char *data;size_t size,capacity;int error;} SteamWriter;
typedef struct {SteamSlice input;size_t offset;unsigned field,wire;uint64_t number;SteamSlice bytes;int error;} SteamReader;
void sw_init(SteamWriter *w,void *out,size_t capacity);
void sw_var(SteamWriter *w,unsigned field,uint64_t value);
void sw_fixed(SteamWriter *w,unsigned field,uint64_t value);
void sw_bytes(SteamWriter *w,unsigned field,const void *data,size_t size);
void sw_string(SteamWriter *w,unsigned field,const char *value);
void sr_init(SteamReader *r,SteamSlice input);
int sr_next(SteamReader *r);
int sr_u64(SteamSlice input,unsigned field,uint64_t *out);
int sr_slice(SteamSlice input,unsigned field,SteamSlice *out);
int sr_string(SteamSlice input,unsigned field,char *out,size_t capacity);
int sr_valid(SteamSlice input);
uint32_t steam_le32(const void *data);
void steam_put32(void *data,uint32_t value);
#endif
