/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Stable library sort modes with deterministic tie-break | Stabilne tryby sortowania biblioteki z deterministycznym rozstrzyganiem remisów */
#include "library_sort.h"
#include "library_search.h"
#include "contract_limits.h"
#include "i18n.h"
const char *library_sort_label(int mode)
{
 static const unsigned labels[]={I18N_KEY_COUNT /* "AppID": diagnostics */,I18N_SORT_NAME_ASC,I18N_SORT_NAME_DESC,I18N_SORT_TIME_ASC,I18N_SORT_TIME_DESC};
 return mode==SORT_APPID?"AppID":mode>0&&mode<SORT_COUNT?i18n_text(labels[mode]):"";
}
static int compare(const ContractApp *a,const ContractApp *b,int mode)
{
 int value=0;
 if(mode==SORT_NAME_ASC||mode==SORT_NAME_DESC){
  if(!a->name[0]!=!b->name[0])return a->name[0]?-1:1;
  value=search_name_compare(a->name,b->name);
  if(mode==SORT_NAME_DESC)value=-value;
 }else if(mode==SORT_TIME_ASC||mode==SORT_TIME_DESC){
  if(!a->has_playtime!=!b->has_playtime)return a->has_playtime?-1:1;
  if(a->has_playtime&&a->playtime_minutes!=b->playtime_minutes)
   value=a->playtime_minutes<b->playtime_minutes?-1:1;
  if(mode==SORT_TIME_DESC)value=-value;
 }
 /* Equal keys and missing values always use ascending AppID, in either direction. */
 return value?value:a->appid<b->appid?-1:a->appid>b->appid?1:0;
}
int library_sort_order(const ContractApp *apps,uint32_t count,int mode,uint32_t *order,uint32_t *scratch)
{
 if(count>CONTRACT_MAX_LIBRARY_GAMES||mode<0||mode>=SORT_COUNT||!order||!scratch||(!apps&&count))return -1;
 for(uint32_t i=0;i<count;++i)order[i]=i;
 /* Bottom-up stable merge: bounded memory, no recursion or runtime qsort import. */
 for(uint32_t width=1;width<count;width*=2){
  for(uint32_t start=0;start<count;start+=2*width){
   uint32_t middle=start+width<count?start+width:count,end=start+2*width<count?start+2*width:count;
   uint32_t left=start,right=middle;
   for(uint32_t out=start;out<end;++out)
    scratch[out]=left<middle&&(right==end||compare(&apps[order[left]],&apps[order[right]],mode)<=0)?order[left++]:order[right++];
  }
  for(uint32_t i=0;i<count;++i)order[i]=scratch[i];
 }
 return 0;
}
