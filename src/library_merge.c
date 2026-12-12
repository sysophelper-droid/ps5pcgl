/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Aggregated library of all providers with per-provider limits | Zbiorcza biblioteka wszystkich dostawców z limitami per dostawca */
#include "library_merge.h"
#include "memory_budget.h"
#include <errno.h>
#include <string.h>
uint32_t library_provider_limit(unsigned provider)
{return provider==PROVIDER_EPIC?LIBRARY_EPIC_MAX:provider<PROVIDER_COUNT?(uint32_t)CONTRACT_MAX_LIBRARY_GAMES:0;}
uint32_t library_merge_range(const ContractApp *apps,uint32_t count,unsigned provider,uint32_t *first)
{
 uint32_t lo=0,hi=apps?count:0;if(first)*first=0;if(provider>=PROVIDER_COUNT)return 0;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(GAME_ID_PROVIDER(apps[mid].appid)<provider)lo=mid+1;else hi=mid;}
 uint32_t start=lo;hi=apps?count:0;
 while(lo<hi){uint32_t mid=lo+(hi-lo)/2;if(GAME_ID_PROVIDER(apps[mid].appid)<=provider)lo=mid+1;else hi=mid;}
 if(first)*first=start;return lo-start;
}
void library_merge_stats(const ContractApp *apps,uint32_t count,LibraryMergeStats *s)
{
 if(!s)return;memset(s,0,sizeof(*s));if(!apps)count=0;s->count=count;
 for(uint32_t i=0;i<count;++i){const ContractApp *a=&apps[i];unsigned p=GAME_ID_PROVIDER(a->appid);
  if(a->app_type>=0&&a->app_type<6)++s->counts[a->app_type];s->missing_names+=!a->name[0];
  s->playtime_counts[0]+=a->has_playtime!=0;s->playtime_counts[1]+=a->has_playtime&&!a->playtime_minutes;
  if(p<PROVIDER_COUNT){++s->provider_apps[p];s->provider_games[p]+=a->app_type==0;s->mask|=1u<<p;}}
 s->playtime_counts[2]=count-s->playtime_counts[0];
}
int library_merge(const LibraryPart *parts,unsigned count,ContractApp **out,uint32_t *out_count,LibraryMergeStats *stats)
{
 if(!out||!out_count||(!parts&&count)||count>PROVIDER_COUNT){errno=EINVAL;return -1;}
 const LibraryPart *by[PROVIDER_COUNT]={0};uint64_t wanted=0;
 for(unsigned i=0;i<count;++i){const LibraryPart *p=&parts[i];
  if(p->provider>=PROVIDER_COUNT||by[p->provider]||(!p->apps&&p->count)){errno=EINVAL;return -1;}
  for(uint32_t k=0;k<p->count;++k){uint32_t id=p->apps[k].appid;
   if(!game_id_valid(id)||GAME_ID_PROVIDER(id)!=p->provider||(k&&id<p->apps[k-1].appid)){errno=EINVAL;return -1;}}
  by[p->provider]=p;wanted+=p->count;}
 uint32_t capacity=wanted>CONTRACT_MAX_LIBRARY_GAMES?CONTRACT_MAX_LIBRARY_GAMES:(uint32_t)wanted;
 ContractApp *merged=memory_calloc(capacity?capacity:1,sizeof(*merged));if(!merged)return -1;
 uint32_t n=0,dropped=0,duplicates=0;
 for(unsigned provider=0;provider<PROVIDER_COUNT;++provider){const LibraryPart *p=by[provider];if(!p)continue;
  uint32_t limit=library_provider_limit(provider),taken=0;
  for(uint32_t k=0;k<p->count;++k){
   if(k&&p->apps[k].appid==p->apps[k-1].appid){++duplicates;continue;}
   if(taken>=limit||n>=CONTRACT_MAX_LIBRARY_GAMES){++dropped;continue;}
   merged[n++]=p->apps[k];++taken;}}
 if(stats){library_merge_stats(merged,n,stats);stats->dropped=dropped;stats->duplicates=duplicates;}
 *out=merged;*out_count=n;return 0;
}
