/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Library index: filter, search and sort over verified app records | Indeks biblioteki: filtrowanie, wyszukiwanie i sortowanie zweryfikowanych rekordów */
#include "library_index.h"
#include "library_search.h"
#include "memory_budget.h"
#include <string.h>
#include <errno.h>
struct LibraryIndex {
 const ContractApp *apps;uint32_t total,count;
 int filter,sort,selected;unsigned providers;char query[SEARCH_MAX_BYTES+1];
 uint32_t *orders[SORT_COUNT],*matches;unsigned char *mask;
 size_t bytes;
};
LibraryIndex *library_index_build(const ContractApp *apps,uint32_t count){
 if(count>CONTRACT_MAX_LIBRARY_GAMES||(!apps&&count)){errno=EINVAL;return NULL;}
 size_t n=count?count:1,bytes=sizeof(LibraryIndex)+n*(sizeof(uint32_t)*(SORT_COUNT+1)+1);
 LibraryIndex *index=memory_calloc(1,bytes);if(!index)return NULL;
 index->apps=apps;index->total=count;index->bytes=bytes;
 uint32_t *cursor=(uint32_t *)(index+1);
 for(unsigned i=0;i<SORT_COUNT;++i){index->orders[i]=cursor;cursor+=n;}index->matches=cursor;cursor+=n;index->mask=(unsigned char *)cursor;
 uint32_t *scratch=memory_alloc(n*sizeof(*scratch));if(!scratch){memory_free(index);return NULL;}
 for(unsigned mode=0;mode<SORT_COUNT;++mode)if(library_sort_order(apps,count,(int)mode,index->orders[mode],scratch)){memory_free(scratch);memory_free(index);return NULL;}
 memory_free(scratch);return index;
}
void library_index_destroy(LibraryIndex *index){if(index)memset(index,0,index->bytes);memory_free(index);}
int library_index_select(LibraryIndex *index,const char *query,int filter,int sort){return library_index_select_providers(index,query,filter,LIBRARY_PROVIDERS_ALL,sort);}
int library_index_select_providers(LibraryIndex *index,const char *query,int filter,unsigned providers,int sort){
 if(!index||!search_query_valid(query)||filter<LIBRARY_FILTER_NOT_GAMES||filter>5||sort<0||sort>=SORT_COUNT||!(providers&LIBRARY_PROVIDERS_ALL))return -1;
 providers&=LIBRARY_PROVIDERS_ALL|LIBRARY_HIDE_FAMILY;
 if(index->selected&&index->filter==filter&&index->sort==sort&&index->providers==providers&&!strcmp(index->query,query))return 0;
 if(!index->selected||strcmp(index->query,query)){
  SearchPattern pattern;if(search_pattern_init(&pattern,query))return -1;
  for(uint32_t i=0;i<index->total;++i)index->mask[i]=(unsigned char)search_pattern_matches(index->apps[i].name,&pattern);
  memcpy(index->query,query,strlen(query)+1);
 }
 index->count=0;for(uint32_t i=0;i<index->total;++i){uint32_t at=index->orders[sort][i];
  if((providers&LIBRARY_HIDE_FAMILY)&&GAME_ID_IS_STEAM(index->apps[at].appid)&&index->apps[at].entitlement==CONTRACT_FAMILY)continue;
  if(index->mask[at]&&(providers==LIBRARY_PROVIDERS_ALL||(providers>>GAME_ID_PROVIDER(index->apps[at].appid)&1u))&&(filter==-1||(filter==LIBRARY_FILTER_NOT_GAMES?index->apps[at].app_type!=0:index->apps[at].app_type==filter)))index->matches[index->count++]=at;}
 index->filter=filter;index->sort=sort;index->providers=providers;index->selected=1;return 0;
}
uint32_t library_index_count(const LibraryIndex *index){return index?index->count:0;}
uint32_t library_index_page(const LibraryIndex *index,uint32_t page,ContractApp out[8]){
 if(!index||!out||page>CONTRACT_MAX_LIBRARY_GAMES/8)return 0;
 uint32_t first=page*8,count=first<index->count?index->count-first:0;if(count>8)count=8;
 memset(out,0,8*sizeof(*out));for(uint32_t i=0;i<count;++i)out[i]=index->apps[index->matches[first+i]];return count;
}
uint32_t library_index_window(const LibraryIndex *index,uint32_t first,uint32_t count,ContractApp *out){
 if(!index||!out||first>=index->count)return 0;
 if(count>index->count-first)count=index->count-first;
 for(uint32_t i=0;i<count;++i)out[i]=index->apps[index->matches[first+i]];return count;
}
int library_index_find(const LibraryIndex *index,uint32_t appid){
 if(index)for(uint32_t i=0;i<index->count;++i)if(index->apps[index->matches[i]].appid==appid)return (int)i;return -1;
}
size_t library_index_bytes(const LibraryIndex *index){return index?index->bytes:0;}
