/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(gog): Private cJSON instance of the GOG modules (wiping allocator) | Prywatna instancja cJSON modułów GOG (alokator czyszczący pamięć)
 * GOG's private cJSON (gog_json.h). cJSON itself retains its MIT license and copyright in third_party/cjson/. */
#include <ctype.h>
#include <float.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gog_json.h"
#include "memory_budget.h"
/* Block = [size_t size | 8 B pad | payload]: the size lets free wipe the whole block. */
enum {GJ_HEAD=16};
static void gj_wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
static void *gj_alloc(size_t n){if(n>SIZE_MAX-GJ_HEAD)return NULL;unsigned char *b=memory_alloc(n+GJ_HEAD);if(!b)return NULL;memcpy(b,&n,sizeof(n));return b+GJ_HEAD;}
static void gj_free(void *p){if(!p)return;unsigned char *b=(unsigned char *)p-GJ_HEAD;size_t n;memcpy(&n,b,sizeof(n));gj_wipe(b,n+GJ_HEAD);memory_free(b);}
static void *gj_realloc(void *p,size_t n){if(!p)return gj_alloc(n);size_t old;memcpy(&old,(unsigned char *)p-GJ_HEAD,sizeof(old));void *q=gj_alloc(n);if(!q)return NULL;memcpy(q,p,old<n?old:n);gj_free(p);return q;}
#define cJSON_Duplicate_rec gogjson_Duplicate_rec   /* the one non-static helper of cJSON.c (contract_json.c links it too) */
#define malloc gj_alloc
#define free gj_free
#define realloc gj_realloc
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
#if __has_warning("-Wunreachable-code-generic-assoc")
#pragma clang diagnostic ignored "-Wunreachable-code-generic-assoc"
#endif
#endif
#include "../third_party/cjson/cJSON.c"
#ifdef __clang__
#pragma clang diagnostic pop
#endif
#undef malloc
#undef free
#undef realloc
cJSON *gog_json_parse(const char *text,size_t size,int *alloc_failed){
 if(alloc_failed)*alloc_failed=0;if(!text||!size||memchr(text,0,size))return NULL;MemoryStats a,b;memory_stats(&a);const char *end=NULL;
 cJSON *j=cJSON_ParseWithLengthOpts(text,size,&end,0);
 if(!j){memory_stats(&b);if(alloc_failed&&b.rejections!=a.rejections)*alloc_failed=1;return NULL;}
 while(end&&end<text+size&&(*end==' '||*end=='\t'||*end=='\r'||*end=='\n'))++end;if(end!=text+size){cJSON_Delete(j);return NULL;}return j;
}
