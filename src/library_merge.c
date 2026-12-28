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
static int retain(const ContractApp *a,const uint32_t *allowed,uint32_t n)
{
 if(!GAME_ID_IS_STEAM(a->appid)||a->entitlement!=CONTRACT_FAMILY)return 0;
 if(!allowed)return 1;
 uint32_t lo=0,hi=n;while(lo<hi){uint32_t m=lo+(hi-lo)/2;if(allowed[m]<a->appid)lo=m+1;else hi=m;}
 return lo<n&&allowed[lo]==a->appid;
}
int library_retain_family(ContractApp **apps,uint32_t *count,const ContractApp *prior,uint32_t total,int time_ready,const uint32_t *allowed,uint32_t allowed_count)
{
 uint32_t i=0,n=0,end=0;
 for(uint32_t j=0;j<total&&*count+n<CONTRACT_MAX_LIBRARY_GAMES;++j){
  const ContractApp *a=prior+j;
  if(!retain(a,allowed,allowed_count))continue;
  while(i<*count&&(*apps)[i].appid<a->appid)++i;
  if(i==*count||(*apps)[i].appid!=a->appid){++n;end=j+1;}
 }
 if(!n)return 0;
 ContractApp *next=memory_realloc(*apps,(*count+n)*sizeof(*next));if(!next)return -1;
 i=*count;uint32_t k=i+n;
 while(end){
  const ContractApp *a=prior+ --end;if(!retain(a,allowed,allowed_count))continue;
  while(i&&next[i-1].appid>a->appid){--i;next[--k]=next[i];}
  if(i&&next[i-1].appid==a->appid)continue;
  next[--k]=*a;if(!time_ready){next[k].has_playtime=0;next[k].playtime_minutes=0;}
 }
 *apps=next;*count+=n;return (int)n;
}
/* Duplicate runs may put the shared copy first. Keep the first personal record. */
static const ContractApp *preferred(const LibraryPart *p,uint32_t *at)
{
 const ContractApp *a=p->apps+*at;
 while(*at+1<p->count&&p->apps[*at+1].appid==a->appid){
  const ContractApp *next=p->apps+ ++*at;
  if(p->provider==PROVIDER_STEAM&&a->entitlement==CONTRACT_FAMILY)a=next;
 }
 return a;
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
 /* Reserve space for every personal row across providers before admitting family games. */
 uint32_t room=capacity;
 for(unsigned p=0;p<PROVIDER_COUNT;++p)if(by[p]){
  uint32_t used=0;
  for(uint32_t k=0;k<by[p]->count&&room&&used<library_provider_limit(p);++k){
   const ContractApp *a=preferred(by[p],&k);
   if(p==PROVIDER_STEAM&&a->entitlement==CONTRACT_FAMILY)continue;
   ++used;--room;
  }
 }
 uint32_t n=0,dropped=0,duplicates=0;
 for(unsigned provider=0;provider<PROVIDER_COUNT;++provider){const LibraryPart *p=by[provider];if(!p)continue;
  uint32_t limit=library_provider_limit(provider),taken=0;
  for(uint32_t k=0;k<p->count;++k){
   uint32_t first=k;const ContractApp *a=preferred(p,&k);duplicates+=k-first;
   if(provider==PROVIDER_STEAM&&a->entitlement==CONTRACT_FAMILY){
    if(!room){++dropped;continue;}--room;
   }
   if(taken>=limit||n>=CONTRACT_MAX_LIBRARY_GAMES){++dropped;continue;}
   merged[n++]=*a;++taken;}}
 if(stats){library_merge_stats(merged,n,stats);stats->dropped=dropped;stats->duplicates=duplicates;}
 *out=merged;*out_count=n;return 0;
}
