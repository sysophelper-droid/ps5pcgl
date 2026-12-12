/* SPDX-License-Identifier: GPL-3.0-or-later
 * Private cJSON instance of the GOG modules (GOG_DESIGN §7.3): the same pinned third_party/cjson source, compiled once
 * more in gog_json.c under gogjson_* names, allocating from memory_budget. Every block carries its size and is wiped
 * before release (also the partial trees cJSON drops on a parse error: they may hold tokens or client secrets), so
 * response trees count against the managed budget and exhausting it fails the parse instead of growing the libc heap.
 * Hooks are fixed at compile time (no cJSON_InitHooks, which would race with the other modules' cJSON). Include this
 * instead of cJSON.h; a translation unit must not include both. */
#ifndef PS5PCGL_GOG_JSON_H
#define PS5PCGL_GOG_JSON_H
#ifdef cJSON__h
#error "gog_json.h must replace cJSON.h, not follow it"
#endif
#include <stddef.h>
#define cJSON_AddArrayToObject gogjson_AddArrayToObject
#define cJSON_AddBoolToObject gogjson_AddBoolToObject
#define cJSON_AddFalseToObject gogjson_AddFalseToObject
#define cJSON_AddItemReferenceToArray gogjson_AddItemReferenceToArray
#define cJSON_AddItemReferenceToObject gogjson_AddItemReferenceToObject
#define cJSON_AddItemToArray gogjson_AddItemToArray
#define cJSON_AddItemToObject gogjson_AddItemToObject
#define cJSON_AddItemToObjectCS gogjson_AddItemToObjectCS
#define cJSON_AddNullToObject gogjson_AddNullToObject
#define cJSON_AddNumberToObject gogjson_AddNumberToObject
#define cJSON_AddObjectToObject gogjson_AddObjectToObject
#define cJSON_AddRawToObject gogjson_AddRawToObject
#define cJSON_AddStringToObject gogjson_AddStringToObject
#define cJSON_AddTrueToObject gogjson_AddTrueToObject
#define cJSON_Compare gogjson_Compare
#define cJSON_CreateArray gogjson_CreateArray
#define cJSON_CreateArrayReference gogjson_CreateArrayReference
#define cJSON_CreateBool gogjson_CreateBool
#define cJSON_CreateDoubleArray gogjson_CreateDoubleArray
#define cJSON_CreateFalse gogjson_CreateFalse
#define cJSON_CreateFloatArray gogjson_CreateFloatArray
#define cJSON_CreateIntArray gogjson_CreateIntArray
#define cJSON_CreateNull gogjson_CreateNull
#define cJSON_CreateNumber gogjson_CreateNumber
#define cJSON_CreateObject gogjson_CreateObject
#define cJSON_CreateObjectReference gogjson_CreateObjectReference
#define cJSON_CreateRaw gogjson_CreateRaw
#define cJSON_CreateString gogjson_CreateString
#define cJSON_CreateStringArray gogjson_CreateStringArray
#define cJSON_CreateStringReference gogjson_CreateStringReference
#define cJSON_CreateTrue gogjson_CreateTrue
#define cJSON_Delete gogjson_Delete
#define cJSON_DeleteItemFromArray gogjson_DeleteItemFromArray
#define cJSON_DeleteItemFromObject gogjson_DeleteItemFromObject
#define cJSON_DeleteItemFromObjectCaseSensitive gogjson_DeleteItemFromObjectCaseSensitive
#define cJSON_DetachItemFromArray gogjson_DetachItemFromArray
#define cJSON_DetachItemFromObject gogjson_DetachItemFromObject
#define cJSON_DetachItemFromObjectCaseSensitive gogjson_DetachItemFromObjectCaseSensitive
#define cJSON_DetachItemViaPointer gogjson_DetachItemViaPointer
#define cJSON_Duplicate gogjson_Duplicate
#define cJSON_free gogjson_free
#define cJSON_GetArrayItem gogjson_GetArrayItem
#define cJSON_GetArraySize gogjson_GetArraySize
#define cJSON_GetErrorPtr gogjson_GetErrorPtr
#define cJSON_GetNumberValue gogjson_GetNumberValue
#define cJSON_GetObjectItem gogjson_GetObjectItem
#define cJSON_GetObjectItemCaseSensitive gogjson_GetObjectItemCaseSensitive
#define cJSON_GetStringValue gogjson_GetStringValue
#define cJSON_HasObjectItem gogjson_HasObjectItem
#define cJSON_InitHooks gogjson_InitHooks
#define cJSON_InsertItemInArray gogjson_InsertItemInArray
#define cJSON_IsArray gogjson_IsArray
#define cJSON_IsBool gogjson_IsBool
#define cJSON_IsFalse gogjson_IsFalse
#define cJSON_IsInvalid gogjson_IsInvalid
#define cJSON_IsNull gogjson_IsNull
#define cJSON_IsNumber gogjson_IsNumber
#define cJSON_IsObject gogjson_IsObject
#define cJSON_IsRaw gogjson_IsRaw
#define cJSON_IsString gogjson_IsString
#define cJSON_IsTrue gogjson_IsTrue
#define cJSON_malloc gogjson_malloc
#define cJSON_Minify gogjson_Minify
#define cJSON_Parse gogjson_Parse
#define cJSON_ParseWithLength gogjson_ParseWithLength
#define cJSON_ParseWithLengthOpts gogjson_ParseWithLengthOpts
#define cJSON_ParseWithOpts gogjson_ParseWithOpts
#define cJSON_Print gogjson_Print
#define cJSON_PrintBuffered gogjson_PrintBuffered
#define cJSON_PrintPreallocated gogjson_PrintPreallocated
#define cJSON_PrintUnformatted gogjson_PrintUnformatted
#define cJSON_ReplaceItemInArray gogjson_ReplaceItemInArray
#define cJSON_ReplaceItemInObject gogjson_ReplaceItemInObject
#define cJSON_ReplaceItemInObjectCaseSensitive gogjson_ReplaceItemInObjectCaseSensitive
#define cJSON_ReplaceItemViaPointer gogjson_ReplaceItemViaPointer
#define cJSON_SetNumberHelper gogjson_SetNumberHelper
#define cJSON_SetValuestring gogjson_SetValuestring
#define cJSON_Version gogjson_Version
#define CJSON_NESTING_LIMIT 64
#include "../third_party/cjson/cJSON.h"
/* Whole input must be one JSON value (trailing JSON whitespace only), no NUL byte, nesting <= 64. NULL on failure;
 * *alloc_failed (may be NULL) = 1 when the managed budget refused an allocation during the parse (counted from
 * memory_stats rejections: a refusal in another thread at the same moment may also set it; both are failures). */
cJSON *gog_json_parse(const char *text,size_t size,int *alloc_failed);
#endif
