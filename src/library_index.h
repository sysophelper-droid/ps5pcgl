/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LIBRARY_INDEX_H
#define PS5PCGL_LIBRARY_INDEX_H
#include "contract.h"
#include "library_sort.h"
#include "library_merge.h"
typedef struct LibraryIndex LibraryIndex;
/* Type filters: -1 every app, 0..5 one app_type, LIBRARY_FILTER_NOT_GAMES
 * every app_type except games (UI 2.0 "DLC i inne" tab). */
#define LIBRARY_FILTER_NOT_GAMES (-2)
/* Immutable verified records are borrowed until destroy. Build all sort orders
 * on the worker; selection caches the query mask and the filtered row index. */
LibraryIndex *library_index_build(const ContractApp *apps,uint32_t count);
void library_index_destroy(LibraryIndex *index);
int library_index_select(LibraryIndex *index,const char *query,int filter,int sort);
/* Same, limited to the providers of mask (bit p = PROVIDER_p of game_id.h, taken from the top bits of each id;
 * LIBRARY_PROVIDERS_ALL = no limit, item 66 platform tabs). 0 or -1 (invalid argument, mask without a known bit). */
int library_index_select_providers(LibraryIndex *index,const char *query,int filter,unsigned providers,int sort);
uint32_t library_index_count(const LibraryIndex *index);
uint32_t library_index_page(const LibraryIndex *index,uint32_t page,ContractApp out[8]);
/* Rows [first, first+count) of the selection: number copied (O(count)). */
uint32_t library_index_window(const LibraryIndex *index,uint32_t first,uint32_t count,ContractApp *out);
int library_index_find(const LibraryIndex *index,uint32_t appid);
size_t library_index_bytes(const LibraryIndex *index);
#endif
