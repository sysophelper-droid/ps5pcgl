/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Steam artwork path lookup per AppID for the active account | Wyszukiwanie ścieżek grafik Steam per AppID dla aktywnego konta */
#include "steam_artwork.h"
#include "steam_vdf.h"
#include "memory_budget.h"
#include <pthread.h>
#include <string.h>
static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static char current_owner[21];static SteamArtwork *items;static size_t total;
void steam_artwork_clear(void){pthread_mutex_lock(&lock);memory_free(items);items=NULL;total=0;memset(current_owner,0,sizeof(current_owner));pthread_mutex_unlock(&lock);}
int steam_artwork_replace(const char *owner,SteamArtwork *entries,size_t count){if(!owner||strlen(owner)!=17||count>20000||(!entries&&count))return -1;for(size_t i=0;i<count;++i)if(!entries[i].appid||(i&&entries[i-1].appid>=entries[i].appid)||!steam_artwork_path_valid(entries[i].path))return -1;pthread_mutex_lock(&lock);memory_free(items);items=entries;total=count;strcpy(current_owner,owner);pthread_mutex_unlock(&lock);return 0;}
int steam_artwork_lookup(const char *owner,uint32_t appid,char path[129]){int found=0;pthread_mutex_lock(&lock);if(owner&&!strcmp(owner,current_owner)){size_t lo=0,hi=total;while(lo<hi){size_t mid=lo+(hi-lo)/2;if(items[mid].appid<appid)lo=mid+1;else hi=mid;}if(lo<total&&items[lo].appid==appid){strcpy(path,items[lo].path);found=1;}}pthread_mutex_unlock(&lock);return found;}
