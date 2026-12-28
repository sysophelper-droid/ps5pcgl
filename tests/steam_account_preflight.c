/* SPDX-License-Identifier: GPL-3.0-or-later
 * Opt-in HOST-ONLY real-account preflight. Credential arrives over stdin,
 * remains in RAM, is never printed, saved, or sent to the PS5/relay/CDN. */
#include "steam_native_internal.h"
#include "steam_artwork.h"
#include "diagnostics.h"
#include "cover_image.h"
#include "memory_budget.h"
#include "net_platform.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <stdlib.h>
#include <mbedtls/sha256.h>
static int failure_stage,failure_code;
void diag_emit(diag_event event,int result,int error){if(event==DIAG_STEAM_FAILED){failure_stage=result;failure_code=error;}}
static int same_catalog(const MetadataSnapshot *a,const MetadataSnapshot *b){
 if(a->count!=b->count||a->packages!=b->packages||memcmp(a->counts,b->counts,sizeof(a->counts))||a->playtime_ready!=b->playtime_ready||memcmp(a->playtime_counts,b->playtime_counts,sizeof(a->playtime_counts)))return 0;
 for(uint32_t i=0;i<a->count;++i){const ContractApp *x=&a->apps[i],*y=&b->apps[i];
  if(x->appid!=y->appid||x->app_type!=y->app_type||strcmp(x->name,y->name)||strcmp(x->source_type,y->source_type)||x->has_playtime!=y->has_playtime||(x->has_playtime&&x->playtime_minutes!=y->playtime_minutes))return 0;
 }return 1;
}
static int wiped(const unsigned char *bytes,size_t count){for(size_t i=0;i<count;++i)if(bytes[i])return 0;return 1;}
int main(int argc,char **argv){
 atomic_int cancelled;atomic_init(&cancelled,0);SteamNative *s=steam_native_create(&cancelled);if(!s)return 2;
 size_t n=fread(s->token,1,STEAM_TOKEN_MAX+1,stdin);if(!n||n>STEAM_TOKEN_MAX){steam_native_destroy(s);return 2;}s->token[n]=0;
 if(argc==2&&!strcmp(argv[1],"--reject-only")){
  /* One invalid signature for this account, never a password guess or a
   * change to the retained credential. Steam must reject it authoritatively. */
  int rc=steam_native_token_identity(s->token,&s->steamid);if(rc){steam_native_destroy(s);return 2;}
  char *signature=strrchr(s->token,'.')+1;*signature=*signature=='A'?'B':'A';
  rc=steam_native_reconnect(s);int result=s->status.result;
  int rejected=rc!=0&&s->status.state==8&&!s->status.steamid[0]&&!s->cm&&wiped((const unsigned char *)s->token,sizeof(s->token));
  steam_native_destroy(s);MemoryStats stats;memory_stats(&stats);
  printf("{\"CM_login\":%d,\"auth_result\":%d,\"invalid_token_rejected\":%s,\"managed_end\":%llu}\n",rc,result,rejected?"true":"false",(unsigned long long)stats.current);
  return !rejected||stats.current?1:0;
 }
 int cover_audit=argc>=2&&!strcmp(argv[1],"--covers-only");
 uint32_t target=0;int canonical=cover_audit&&argc==4&&!strcmp(argv[3],"--canonical-artwork");if(cover_audit&&argc>=3){char *end=NULL;unsigned long id=strtoul(argv[2],&end,10);if(!id||id>UINT32_MAX||!end||*end){steam_native_destroy(s);return 2;}target=(uint32_t)id;}
 if(cover_audit&&(argc>4||(argc==4&&!canonical))){steam_native_destroy(s);return 2;}
 if(argc!=1&&!cover_audit){steam_native_destroy(s);return 2;}
 int login=steam_native_token_identity(s->token,&s->steamid);if(!login)login=steam_native_reconnect(s);MetadataSnapshot data={0};
 uint64_t catalog_start=np_milliseconds();int catalog=login?STEAM_IO_PROTOCOL:steam_native_catalog(s,&data);uint64_t catalog_ms=np_milliseconds()-catalog_start;unsigned images=0,attempted=0;
 if(cover_audit){
  unsigned groups=0,mixed=0,fetched=0,decoded=0,decode_failed=0,fetch_failed=0,changed_body=0,protocol=0,limit=0,other=0,refreshes=0;
  uint32_t *pixels=memory_alloc(COVER_PIXELS*sizeof(uint32_t));
  if(!catalog&&pixels)for(uint32_t i=0;i<data.count&&groups<6;++i)if(data.apps[i].app_type==0&&(!target||data.apps[i].appid==target)){
   unsigned good=0,bad=0;unsigned char first_hash[32]={0};int has_hash=0;++groups;
   for(unsigned repeat=0;repeat<(target?18u:6u);++repeat){
    if(target&&repeat&&repeat%6==0){MetadataSnapshot again={0};int result=steam_native_catalog(s,&again);int still_owned=0;for(uint32_t k=0;k<again.count;++k)if(again.apps[k].appid==target&&again.apps[k].app_type==0)still_owned=1;if(result||!still_owned){catalog=result?result:STEAM_IO_PROTOCOL;memory_free(again.family_allowed);memory_free(again.apps);break;}++refreshes;memory_free(again.family_allowed);memory_free(again.apps);}
    if(canonical){SteamArtwork *art=memory_calloc(1,sizeof(*art));if(!art){catalog=STEAM_IO_LIMIT;break;}art->appid=target;strcpy(art->path,"library_600x900.jpg");if(steam_artwork_replace(s->status.steamid,art,1)){memory_free(art);catalog=STEAM_IO_PROTOCOL;break;}}
    unsigned char *body=NULL;size_t size=0;int rc=steam_native_cover(s->status.steamid,data.apps[i].appid,&cancelled,&body,&size);
    if(rc){++fetch_failed;++bad;if(rc==STEAM_IO_PROTOCOL)++protocol;else if(rc==STEAM_IO_LIMIT)++limit;else ++other;}
    else{++fetched;unsigned char hash[32];mbedtls_sha256(body,size,hash,0);if(has_hash&&memcmp(hash,first_hash,32))++changed_body;if(!has_hash){memcpy(first_hash,hash,32);has_hash=1;}
     if(cover_image_decode(body,size,pixels)){++decode_failed;++bad;}else{++decoded;++good;}}
    memory_free(body);steam_native_poll(s);
   }if(good&&bad)++mixed;
  }
  memory_free(pixels);memory_free(data.family_allowed);memory_free(data.apps);steam_native_logout(s);steam_native_destroy(s);MemoryStats stats;memory_stats(&stats);
  printf("{\"CM_login\":%d,\"catalog_result\":%d,\"catalog_ms\":%llu,\"sampled_games\":%u,\"mixed_success_games\":%u,\"fetched\":%u,\"decoded\":%u,\"decode_failed\":%u,\"fetch_failed\":%u,\"changed_image_bytes\":%u,\"protocol_errors\":%u,\"size_errors\":%u,\"other_fetch_errors\":%u,\"catalog_refreshes\":%u,\"managed_end\":%llu}\n",login,catalog,(unsigned long long)catalog_ms,groups,mixed,fetched,decoded,decode_failed,fetch_failed,changed_body,protocol,limit,other,refreshes,(unsigned long long)stats.current);
  return login||catalog||!groups||stats.current?1:0;
 }
 if(!catalog)for(uint32_t i=0;i<data.count&&attempted<3;++i)if(data.apps[i].app_type==0){++attempted;unsigned char *body=NULL;size_t size=0;int rc=steam_native_cover(s->status.steamid,data.apps[i].appid,&cancelled,&body,&size);uint32_t *pixels=memory_alloc(COVER_PIXELS*sizeof(uint32_t));if(!rc&&pixels&&!cover_image_decode(body,size,pixels))++images;memory_free(pixels);memory_free(body);steam_native_poll(s);}
 unsigned counts[6];memcpy(counts,data.counts,sizeof(counts));unsigned total=data.count,packages=data.packages,known=data.playtime_counts[0],zero=data.playtime_counts[1],missing=data.playtime_counts[2];
 int time_ready=data.playtime_ready,reconnected=0,refetch=STEAM_IO_PROTOCOL,parity=0;uint64_t refetch_ms=0;
 char owner[21];memcpy(owner,s->status.steamid,sizeof(owner));uint32_t first=data.count?data.apps[0].appid:0;
 if(!login&&!catalog){
  /* Close a real authenticated transport and exercise production automatic
   * reconnect, without another QR or any token transfer to the console. */
  steam_native_interrupt(s);uint64_t deadline=np_milliseconds()+45000;
  while(s->status.state==7&&np_milliseconds()<deadline){steam_native_poll(s);usleep(100000);}
  reconnected=s->status.state==3&&!strcmp(owner,s->status.steamid)&&!s->status.challenge[0];
  if(reconnected){MetadataSnapshot again={0};uint64_t started=np_milliseconds();refetch=steam_native_catalog(s,&again);refetch_ms=np_milliseconds()-started;if(!refetch)parity=same_catalog(&data,&again);memory_free(again.family_allowed);memory_free(again.apps);}
 }
 memory_free(data.family_allowed);memory_free(data.apps);steam_native_logout(s);
 char path[129];int logout_clean=s->status.state==0&&!s->status.steamid[0]&&!s->status.challenge[0]&&!s->cm&&!s->steamid&&wiped((const unsigned char *)s->token,sizeof(s->token))&&wiped(s->request_id,sizeof(s->request_id))&&!steam_artwork_lookup(owner,first,path);
 steam_secure_zero(owner,sizeof(owner));steam_native_destroy(s);MemoryStats stats;memory_stats(&stats);
 printf("{\"CM_login\":%d,\"catalog_result\":%d,\"catalog_ms\":%llu,\"refetch_ms\":%llu,\"failure_stage\":%d,\"failure_code\":%d,\"apps\":%u,\"packages\":%u,\"types\":[%u,%u,%u,%u,%u,%u],\"time_ready\":%s,\"known_time\":%u,\"zero_time\":%u,\"missing_time\":%u,\"images_attempted\":%u,\"images_decoded\":%u,\"reconnected_without_QR\":%s,\"refetch_result\":%d,\"refetch_matches\":%s,\"logout_RAM_cleared\":%s,\"managed_end\":%llu}\n",login,catalog,(unsigned long long)catalog_ms,(unsigned long long)refetch_ms,failure_stage,failure_code,total,packages,counts[0],counts[1],counts[2],counts[3],counts[4],counts[5],time_ready?"true":"false",known,zero,missing,attempted,images,reconnected?"true":"false",refetch,parity?"true":"false",logout_clean?"true":"false",(unsigned long long)stats.current);
 return login||catalog||!reconnected||refetch||!parity||!logout_clean||stats.current?1:0;
}
