/* SPDX-License-Identifier: GPL-3.0-or-later
 * Deterministic native-heap pressure, not a claim about PS5's exact heap size. */
#include <stdlib.h>
#include <stdint.h>
#include <errno.h>
#include <string.h>
#include <stddef.h>
#include <assert.h>
typedef union {max_align_t align;struct {size_t size;} data;} Block;
static size_t used,limit=16*1024*1024;
void *budget_test_malloc(size_t size){if(size>limit-used){errno=ENOMEM;return NULL;}Block *p=malloc(sizeof(*p)+size);if(!p)return NULL;p->data.size=size;used+=size;return p+1;}
void budget_test_free(void *pointer){if(pointer){Block *p=(Block *)pointer-1;used-=p->data.size;free(p);}}
void *budget_test_realloc(void *pointer,size_t size){if(!pointer)return budget_test_malloc(size);Block *p=(Block *)pointer-1;size_t old=p->data.size;if(size>old&&size-old>limit-used){errno=ENOMEM;return NULL;}Block *next=realloc(p,sizeof(*p)+size);if(!next)return NULL;used=used-old+size;next->data.size=size;return next+1;}
size_t budget_test_heap_used(void){return used;}
