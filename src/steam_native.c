/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Native Steam session: QR login, CM logon, reconnect, tokens | Natywna sesja Steam: logowanie QR, logowanie CM, ponowne łączenie, tokeny */
#include "steam_native_internal.h"
#include "memory_budget.h"
#include "steam_artwork.h"
#include "steam_session_store.h"
#include "qr_code.h"
#include "net_platform.h"
#include "diagnostics.h"
#include "game_id.h"
#include "../third_party/cjson/cJSON.h"
#include <mbedtls/base64.h>
#include <mbedtls/sha256.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
void steam_secure_zero(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static int auth_error(int r){return r==5||r==15||r==18||r==26||r==27||r==63||r==65||r==85||r==88||r==121;}
int steam_native_token_identity(const char *token,uint64_t *id){
 size_t n=strlen(token);if(!n||n>STEAM_TOKEN_MAX)return -1;const char *first=strchr(token,'.'),*second=first?strchr(first+1,'.'):NULL;if(!first||!second||strchr(second+1,'.')||first==token||second==first+1||!second[1])return -1;
 size_t length=(size_t)(second-first-1);if(length>6000)return -1;char base64[6004];memcpy(base64,first+1,length);for(size_t i=0;i<length;++i){if(base64[i]=='-')base64[i]='+';else if(base64[i]=='_')base64[i]='/';}while(length%4)base64[length++]='=';unsigned char raw[4504];size_t size=0;if(mbedtls_base64_decode(raw,sizeof(raw)-1,&size,(const unsigned char *)base64,length))return -1;raw[size]=0;
 cJSON *json=memchr(raw,0,size)?NULL:cJSON_ParseWithLengthOpts((const char *)raw,size+1,NULL,1);steam_secure_zero(raw,sizeof(raw));steam_secure_zero(base64,sizeof(base64));if(!json)return -1;
 const cJSON *sub=cJSON_GetObjectItemCaseSensitive(json,"sub"),*aud=cJSON_GetObjectItemCaseSensitive(json,"aud"),*exp=cJSON_GetObjectItemCaseSensitive(json,"exp");int client=0;if(cJSON_IsArray(aud))for(const cJSON *a=aud->child;a;a=a->next)if(cJSON_IsString(a)&&!strcmp(a->valuestring,"client"))client=1;
 uint64_t value=0;int valid=cJSON_IsString(sub)&&strlen(sub->valuestring)==17&&cJSON_IsNumber(exp)&&exp->valuedouble>(double)time(NULL)+10&&client;
 if(valid)for(unsigned i=0;i<17;++i){unsigned d=(unsigned char)sub->valuestring[i]-'0';if(d>9){valid=0;break;}value=value*10+d;}
 valid=valid&&(value>>56)==1&&((value>>52)&15)==1&&((value>>32)&0xfffff)==1&&(uint32_t)value!=0;cJSON_Delete(json);if(!valid)return -1;*id=value;return 0;
}
static void lifecycle(SteamNative *s,unsigned event){
 if(s->hooks)s->hooks->session(s,event,(SteamSlice){0});
}
static void licences_clear(SteamNative *s){
 if(s->licenses)steam_secure_zero(s->licenses,s->license_count*sizeof(*s->licenses));
 if(s->foreign)steam_secure_zero(s->foreign,s->foreign_count*sizeof(*s->foreign));
 memory_free(s->licenses);memory_free(s->foreign);s->licenses=NULL;s->foreign=NULL;
 s->license_count=s->foreign_count=0;s->foreign_limit=s->license_ready=0;steam_family_clear(&s->family);
 memset(s->license_stats,0,sizeof(s->license_stats));
}
void steam_native_disconnect(SteamNative *s){lifecycle(s,NATIVE_DISCONNECT);steam_cm_destroy(s->cm);s->cm=NULL;s->logged_on=0;licences_clear(s);memory_free(s->owned_depots);s->owned_depots=NULL;s->owned_depot_count=0;s->owned_depot_ready=0;memory_free(s->owned_pkg_apps);s->owned_pkg_apps=NULL;s->owned_pkg_app_count=0;}
static void clear_presence(SteamNative *s){
 s->playing_app=s->playing_owner=s->presence_app=s->presence_player=s->presence_owner=0;s->playing_blocked=s->presence_blocked=0;
}
static void discard_request(SteamNative *s){
 if(s->store_enabled){
  char file[1056];snprintf(file,sizeof(file),"%s/presence.req",s->store_directory);(void)unlink(file);
  snprintf(file,sizeof(file),"%s/presence.req.tmp",s->store_directory);(void)unlink(file);
 }
}
static void clear_account_cache(SteamNative *s){
 memory_free(s->app_cache_text);s->app_cache_text=NULL;s->app_cache_size=0;s->app_cache_id=0;s->app_cache_owner=0;
 memory_free(s->owned_games);s->owned_games=NULL;s->owned_game_count=0;s->owned_games_owner=0;
}
static void invalid(SteamNative *s){discard_request(s);clear_presence(s);clear_account_cache(s);lifecycle(s,NATIVE_LOGOUT);steam_artwork_clear();steam_native_disconnect(s);steam_secure_zero(s->token,sizeof(s->token));steam_secure_zero(s->request_id,sizeof(s->request_id));s->request_size=0;s->steamid=0;s->status.state=8;memset(s->status.steamid,0,sizeof(s->status.steamid));memset(s->status.challenge,0,sizeof(s->status.challenge));steam_secure_zero(s->status.persona,sizeof(s->status.persona));steam_secure_zero(s->saved_digest,sizeof(s->saved_digest));
 if(s->store_enabled){(void)steam_session_store_begin_logout(s->store_directory);(void)steam_session_store_clear_credentials(s->store_directory);s->store_state=STEAM_STORE_PENDING;}}
static void persist(SteamNative *s){
 if(!s->store_enabled||s->status.state!=3||s->logged_on!=1||!s->token[0]||np_milliseconds()<s->store_retry)return;
 unsigned char digest[32];if(mbedtls_sha256((const unsigned char *)s->token,strlen(s->token),digest,0)){s->store_state=STEAM_STORE_ERROR;return;}
 if(s->store_state!=STEAM_STORE_SAVED||memcmp(digest,s->saved_digest,32)){
  if(steam_session_store_save(s->store_directory,s->token)){s->store_state=STEAM_STORE_ERROR;s->store_retry=np_milliseconds()+60000;}
  else{s->store_state=STEAM_STORE_SAVED;memcpy(s->saved_digest,digest,32);s->store_retry=0;}
 }steam_secure_zero(digest,sizeof(digest));
}
int steam_native_set_store(SteamNative *s,const char *directory){
 if(!s||!directory||directory[0]!='/'||strlen(directory)>1000||s->logged_on)return -1;
 strcpy(s->store_directory,directory);s->store_enabled=1;s->store_state=STEAM_STORE_EMPTY;return 0;
}
int steam_native_storage_state(const SteamNative *s){return s?s->store_state:STEAM_STORE_RAM;}
/* The saved session into RAM without the network: the token's owner is published as state 7 (offline, saved session)
 * before any CM answer, so the cached library can be shown at once (O1, docs/research/PEERS_2026-12-12.md); the CM still
 * confirms the same SteamID in steam_native_reconnect. *loaded: a session was read now (the caller reconnects). */
static int restore_local(SteamNative *s,int *loaded){
 *loaded=0;if(!s||!s->store_enabled||s->restore_checked)return 0;s->restore_checked=1;
 int rc=steam_session_store_load(s->store_directory,s->token);
 if(rc==1){s->store_state=STEAM_STORE_EMPTY;return 0;}
 if(rc==2){s->store_state=STEAM_STORE_PENDING;return 1;}
 if(rc){s->store_state=STEAM_STORE_ERROR;return 0;}
 if(steam_native_token_identity(s->token,&s->steamid)){invalid(s);return STEAM_IO_PROTOCOL;}
 mbedtls_sha256((const unsigned char *)s->token,strlen(s->token),s->saved_digest,0);s->store_state=STEAM_STORE_SAVED;
 snprintf(s->status.steamid,sizeof(s->status.steamid),"%llu",(unsigned long long)s->steamid);
 lifecycle(s,NATIVE_RESTORE);
 s->retries=0;s->retry_deadline=np_milliseconds()+240000;s->next_retry=np_milliseconds()+5000;s->status.state=7;*loaded=1;return 0;
}
int steam_native_restore_saved(SteamNative *s){int loaded,rc=restore_local(s,&loaded);return rc?rc:loaded?2:0;}
int steam_native_restore(SteamNative *s){int loaded,rc=restore_local(s,&loaded);return rc||!loaded?rc:steam_native_reconnect(s);}
int steam_native_finish_logout(SteamNative *s){
 if(!s||!s->store_enabled)return 0;int rc=steam_session_store_finish_logout(s->store_directory);s->store_state=rc?STEAM_STORE_PENDING:STEAM_STORE_EMPTY;return rc;
}
/* Persona name (B1): valid UTF-8, no C0/DEL/C1 controls, no surrogates or overlongs, 1..128 bytes (epic_auth display_text). */
static int persona_text(const char *s){const unsigned char *p=(const unsigned char *)s;size_t n=strlen(s);if(!n||n>128)return 0;
 for(size_t i=0;i<n;){unsigned c=p[i],k=c<0x80?0:(c&0xe0)==0xc0?1:(c&0xf0)==0xe0?2:(c&0xf8)==0xf0?3:9;if(k==9||i+k>=n)return 0;if(c<32||c==127)return 0;
  uint32_t v=k?c&(0x3fu>>k):c;for(unsigned j=1;j<=k;++j){if((p[i+j]&0xc0)!=0x80)return 0;v=(v<<6)|(p[i+j]&0x3f);}
  if((k==1&&v<0x80)||(k==2&&(v<0x800||(v>=0xd800&&v<=0xdfff)))||(k==3&&(v<0x10000||v>0x10ffff))||(v>=0x80&&v<0xa0))return 0;i+=k+1;}return 1;}
/* Keep owner/package pairs separate, including their PICS tokens. The optional
 * allocation can fail or fill before the last personal licence arrives. */
static int foreign_order(const void *x,const void *y){
 const FamilyLicense *a=x,*b=y;
 if(a->owner!=b->owner)return a->owner<b->owner?-1:1;
 return a->id<b->id?-1:a->id>b->id;
}
static int license_list(SteamNative *s,SteamSlice body){
 uint64_t result=2;if(body.size>STEAM_MESSAGE_LIMIT||sr_u64(body,1,&result)!=1||result!=1)return STEAM_IO_PROTOCOL;
 SteamLicense *own=memory_calloc(STEAM_LICENSE_MAX,sizeof(*own));if(!own)return STEAM_IO_LIMIT;
 size_t count=0,n=0,cap=0;FamilyLicense *foreign=NULL;int limit=0,rc=STEAM_IO_PROTOCOL;
 uint32_t stats[4]={0},skipped=0;SteamReader r;sr_init(&r,body);
 while(sr_next(&r)>0)if(r.field==2){
  uint64_t id=0,owner=0,flags=0,token=0;
  if(r.wire!=2)goto done;
  SteamReader row;sr_init(&row,r.bytes);unsigned seen=0;int personal=0,bad=0;
  while(sr_next(&row)>0){
   if(row.field!=1&&row.field!=7&&row.field!=12&&row.field!=17)continue;
   /* Owner can be the last field. Validate the whole row before deciding
    * whether its error affects the player's transaction. */
   if(row.field==12&&row.number==(uint32_t)s->steamid)personal=1;
   if(row.wire||(seen&(1u<<row.field))||(row.field!=17&&row.number>UINT32_MAX)){bad=1;continue;}
   seen|=1u<<row.field;
   if(row.field==1)id=row.number;else if(row.field==7)flags=row.number;else if(row.field==12)owner=row.number;else token=row.number;
  }
  if(row.error&&!owner)goto done;
  if(!personal){
   if(row.error||bad||!(seen&2)){++stats[1];++skipped;continue;}
   ++stats[1];if(!owner||!id||(flags&8)||limit)continue;
   if(n==cap){
    size_t next=cap?cap*2:64;if(next>STEAM_FAMILY_LICENSES)next=STEAM_FAMILY_LICENSES;
    FamilyLicense *more=next>cap?memory_realloc(foreign,next*sizeof(*more)):NULL;
    if(!more){limit=1;continue;}foreign=more;cap=next;
   }
   foreign[n++]=(FamilyLicense){(uint32_t)id,(uint32_t)owner,token};continue;
  }
  if(bad||row.error||!(seen&2))goto done;
  if(flags&8){++stats[0];continue;}
  size_t i;for(i=0;i<count;++i)if(own[i].id==id)break;
  if(i<count){if(own[i].token!=token)goto done;continue;}
  if(count==STEAM_LICENSE_MAX){rc=STEAM_IO_LIMIT;goto done;}
  own[count++]=(SteamLicense){(uint32_t)id,token};
  if(flags&(4|16|32|1024|2048|8192))++stats[2];if(flags)++stats[3];
 }
 if(r.error)goto done;
 if(n)qsort(foreign,n,sizeof(*foreign),foreign_order);
 size_t kept=0,members=0;
 for(size_t i=0,next;i<n&&!limit;i=next){
  int conflict=0;next=i+1;
  while(next<n&&!foreign_order(foreign+i,foreign+next)){if(foreign[i].token!=foreign[next].token)conflict=1;++next;}
  if(conflict){skipped+=(uint32_t)(next-i);continue;}
  if(!kept||foreign[kept-1].owner!=foreign[i].owner){if(++members>=STEAM_FAMILY_MEMBERS){limit=1;break;}}
  foreign[kept++]=foreign[i];
 }
 if(limit)kept=0;
 if(n>kept)steam_secure_zero(foreign+kept,(n-kept)*sizeof(*foreign));
 licences_clear(s);s->licenses=own;s->license_count=count;own=NULL;
 if(kept){s->foreign=foreign;s->foreign_count=kept;foreign=NULL;}
 s->foreign_limit=limit;s->license_ready=1;++s->license_generation;memcpy(s->license_stats,stats,sizeof(stats));rc=0;
 diag_emit(DIAG_CATALOG_BREAKDOWN,83,(int)skipped);
done:
 if(own)steam_secure_zero(own,count*sizeof(*own));if(foreign)steam_secure_zero(foreign,n*sizeof(*foreign));
 memory_free(own);memory_free(foreign);return rc;
}
int steam_native_notify(void *ctx,unsigned kind,SteamSlice header,SteamSlice body){
 SteamNative *s=ctx;(void)header;
 if((kind==767||kind==766)&&s->hooks){s->hooks->friends(s,kind,body);return 0;}
 if(kind==751){uint64_t result=2,heartbeat=30;if(sr_u64(body,1,&result)<0||sr_u64(body,3,&heartbeat)<0)return STEAM_IO_PROTOCOL;s->status.result=(int)result;
  if(result!=1){diag_emit(DIAG_STEAM_FAILED,4,(int)result);s->logged_on=-1;s->status.state=auth_error((int)result)?8:9;return 0;}
  uint64_t id=steam_cm_steamid(s->cm);if(id!=s->steamid){s->logged_on=-1;s->status.state=8;return 0;}
  /* Optional CDN cell (field 7): a malformed or absent value means cell 0 (any). */
  uint64_t cell=0;s->cell_id=sr_u64(body,7,&cell)==1&&cell<=UINT32_MAX?(uint32_t)cell:0;s->logged_on=1;s->heartbeat=heartbeat<5?5:heartbeat>120?120:(unsigned)heartbeat;s->last_heartbeat=np_milliseconds();return 0;
 }
 /* ClientAccountInfo (B1): persona_name (1) shown in Ustawienia, never logged. Optional: a missing, oversized or invalid
  * name leaves "" and never breaks the CM session; Steam may send it twice (the last one wins, also an invalid one). */
 if(kind==768){char name[129]={0};int ok=sr_string(body,1,name,sizeof(name))==1&&persona_text(name);if(ok)memcpy(s->status.persona,name,sizeof(name));else steam_secure_zero(s->status.persona,sizeof(s->status.persona));steam_secure_zero(name,sizeof(name));diag_emit(DIAG_STEAM_STAGE,ok?16:17,0);return 0;}
 if(kind==9600){uint64_t blocked=0;if(sr_u64(body,2,&blocked)<0)return STEAM_IO_PROTOCOL;s->playing_blocked=blocked!=0;if(blocked&&s->playing_app)s->presence_blocked=1;return 0;}   /* ClientPlayingSessionState */
 if(kind==757){uint64_t result=0;if(sr_u64(body,1,&result)<0)return STEAM_IO_PROTOCOL;s->status.result=(int)result;s->logged_on=-1;s->status.state=auth_error((int)result)?8:7;return 0;}
 if(kind==780)return license_list(s,body);
 return 0;
}
void steam_native_set_preview(SteamNative *s,SteamCatalogPreview cb,void *context){s->preview=cb;s->preview_context=cb?context:NULL;}
void steam_native_set_progress(SteamNative *s,SteamSyncProgress progress,void *context){if(s){s->progress=progress;s->progress_context=progress?context:NULL;}}
/* The standalone presence process reads its request before creating its one
 * session. Never use a lender from a different saved login or a previous game. */
static struct {uint32_t app,player,owner;} presence;
void steam_native_presence_bind(uint32_t app,uint32_t player,uint32_t owner){
 presence.app=app;presence.player=player;presence.owner=owner;
}
SteamNative *steam_native_create(atomic_int *cancelled){
 SteamNative *s=memory_calloc(1,sizeof(*s));if(s){s->cancelled=cancelled;s->status.poll_ms=1000;
  s->presence_app=presence.app;s->presence_player=presence.player;s->presence_owner=presence.owner;}
 if(presence.app)steam_secure_zero(&presence,sizeof(presence));return s;
}
void steam_native_cancel(SteamNative *s){if(!s)return;lifecycle(s,NATIVE_CLEAR);clear_account_cache(s);steam_artwork_clear();steam_native_disconnect(s);steam_secure_zero(s->token,sizeof(s->token));steam_secure_zero(s->request_id,sizeof(s->request_id));s->request_size=0;s->steamid=0;clear_presence(s);steam_secure_zero(&s->status,sizeof(s->status));s->status=(SteamNativeStatus){.state=5,.poll_ms=1000};}
void steam_native_destroy(SteamNative *s){if(!s)return;steam_native_cancel(s);steam_secure_zero(s,sizeof(*s));memory_free(s);}
static int connect_cm(SteamNative *s){s->cm=steam_cm_create(s->cancelled,steam_native_notify,s);return s->cm?steam_cm_connect(s->cm):STEAM_IO_LIMIT;}
int steam_native_begin(SteamNative *s){
 discard_request(s);lifecycle(s,NATIVE_LOGOUT);steam_native_cancel(s);s->restore_checked=1;
 if(s->store_enabled){int error=steam_session_store_begin_logout(s->store_directory);if(steam_session_store_clear_credentials(s->store_directory))error=-1;if(!error&&steam_session_store_finish_logout(s->store_directory))error=-1;s->store_state=error?STEAM_STORE_ERROR:STEAM_STORE_EMPTY;steam_secure_zero(s->saved_digest,sizeof(s->saved_digest));s->store_retry=0;}
 /* An unwritable store (e.g. read-only private root) must not block login: the
  * session then stays in RAM and the UI reports that it will not be remembered. */
 s->status.state=2;int rc=connect_cm(s);if(rc){s->status.state=9;return rc;}
 unsigned char body[160],device[128];SteamWriter w,d;sw_init(&d,device,sizeof(device));sw_string(&d,1,"PS5 PC Game Launcher");sw_var(&d,2,1);sw_var(&d,3,20);sw_var(&d,4,1);sw_init(&w,body,sizeof(body));sw_bytes(&w,3,device,d.size);SteamSlice reply;int result;
 rc=steam_cm_request(s->cm,9804,(SteamSlice){body,w.size},"Authentication.BeginAuthSessionViaQR#1",10000,&reply,&result);if(rc){s->status.state=9;return rc;}s->status.result=result;
 SteamSlice request;if(result!=1||sr_u64(reply,1,&s->client_id)!=1||!s->client_id||sr_string(reply,2,s->status.challenge,sizeof(s->status.challenge))!=1||sr_slice(reply,3,&request)!=1||!request.size||request.size>sizeof(s->request_id)){s->status.state=9;return STEAM_IO_PROTOCOL;}
 memcpy(s->request_id,request.data,request.size);s->request_size=request.size;uint64_t interval_bits=0;int has=sr_u64(reply,4,&interval_bits);float seconds=1;if(has==1){uint32_t bits=(uint32_t)interval_bits;memcpy(&seconds,&bits,4);}if(has<0||!(seconds>=.5f&&seconds<=30)){s->status.state=9;return STEAM_IO_PROTOCOL;}
 s->status.poll_ms=(unsigned)(seconds*1000);s->qr_deadline=np_milliseconds()+120000;s->status.expires_at=(uint64_t)time(NULL)+120;s->next_poll=np_milliseconds()+s->status.poll_ms;s->status.state=1;if(!steam_qr_uri_valid(s->status.challenge)){s->status.state=9;return STEAM_IO_PROTOCOL;}return 0;
}
static int games_played(SteamNative *s,uint32_t appid);
static int logon(SteamNative *s){
 steam_native_disconnect(s);lifecycle(s,NATIVE_CONNECT);int rc=connect_cm(s);if(rc)return rc;steam_cm_identity(s->cm,s->steamid,0);unsigned char request[STEAM_TOKEN_MAX+256],ip[16],random[4];if(np_random(random,4))return STEAM_IO_ERROR;
 SteamWriter w,addr;sw_init(&addr,ip,sizeof(ip));sw_var(&addr,1,steam_le32(random));sw_init(&w,request,sizeof(request));sw_var(&w,1,65580);sw_string(&w,6,"english");sw_var(&w,7,20);sw_var(&w,8,1);sw_bytes(&w,11,ip,addr.size);sw_string(&w,96,"PS5 PC Game Launcher");sw_var(&w,102,1);sw_string(&w,108,s->token);
 rc=w.error?STEAM_IO_LIMIT:steam_cm_send(s->cm,5514,(SteamSlice){request,w.size},0,NULL);steam_secure_zero(request,sizeof(request));if(rc)return rc;
 uint64_t deadline=np_milliseconds()+30000;for(uint64_t now;!s->logged_on&&(now=np_milliseconds())<deadline;){rc=steam_cm_pump(s->cm,(unsigned)(deadline-now));if(rc)return rc;}
 if(s->logged_on!=1)return s->status.state==8?STEAM_IO_PROTOCOL:STEAM_IO_TIMEOUT;s->status.state=3;s->status.result=1;snprintf(s->status.steamid,sizeof(s->status.steamid),"%llu",(unsigned long long)s->steamid);s->status.challenge[0]=0;s->retries=0;s->last_renewal=np_milliseconds();
 if(s->playing_app&&games_played(s,s->playing_app))s->playing_app=s->playing_owner=0;   /* the new CM session plays the same game */
 persist(s);lifecycle(s,NATIVE_CONNECTED);
 if(s->hooks&&s->hooks->flush(s)){steam_native_interrupt(s);return STEAM_IO_ERROR;}
 return 0;
}
/* CMsgClientGamesPlayed: games_played (1) = [{game_id (2, fixed64) = appid}] (steam-user gamesPlayed); empty = none. */
static int games_played(SteamNative *s,uint32_t appid){
 unsigned char body[32],game[16];SteamWriter w,g;sw_init(&w,body,sizeof(body));
 if(appid){
  if(s->presence_app&&(s->presence_app!=appid||s->presence_player!=(uint32_t)s->steamid))return STEAM_IO_PROTOCOL;
  uint32_t owner=s->playing_app==appid?s->playing_owner:s->presence_app?s->presence_owner:steam_family_owner(s,appid);
  sw_init(&g,game,sizeof(game));sw_fixed(&g,2,appid);
  if(owner)sw_var(&g,12,owner); /* GamePlayed.owner_id is the copy owner's account ID */
  if(g.error)return STEAM_IO_LIMIT;sw_bytes(&w,1,game,g.size);s->playing_owner=owner;
 }else s->playing_owner=0;
 return w.error?STEAM_IO_LIMIT:steam_cm_send(s->cm,5410,(SteamSlice){w.size?body:NULL,w.size},0,NULL);
}
int steam_native_games_played(SteamNative *s,uint32_t appid){
 if(!s||(appid&&!game_id_steam_appid(appid)))return STEAM_IO_PROTOCOL;
 if(s->status.state!=3||s->logged_on!=1||!s->cm){s->playing_app=0;return STEAM_IO_PROTOCOL;}   /* offline: no report, nothing queued */
 int rc=games_played(s,appid);if(rc)return rc;s->playing_app=appid;if(!appid)s->playing_blocked=0;else if(s->playing_blocked)s->presence_blocked=1;return 0;
}
int steam_native_playing_blocked(const SteamNative *s){return s&&s->playing_blocked;}
uint32_t steam_native_playing_app(const SteamNative *s){return s&&s->status.state==3&&s->logged_on==1?s->playing_app:0;}
/* Presence payload end (docs/PLAYTIME.md): ClientLogOff on a live CM, then RAM only is wiped; the saved session stays. */
void steam_native_log_off(SteamNative *s){if(!s)return;
 if(s->presence_blocked&&s->store_enabled){
  char file[1056];snprintf(file,sizeof(file),"%s/presence.blocked",s->store_directory);
  int fd=open(file,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0600);if(fd>=0)close(fd);
 }
 if(s->cm&&s->logged_on==1)(void)steam_cm_send(s->cm,706,(SteamSlice){0},0,NULL);steam_native_cancel(s);s->status.state=0;s->restore_checked=1;}
int steam_native_reconnect(SteamNative *s){if(!s->token[0]){s->status.state=0;return 0;}uint64_t id;if(steam_native_token_identity(s->token,&id)||id!=s->steamid){invalid(s);return STEAM_IO_PROTOCOL;}
 /* The saved token names its owner: publish it before the CM answers, so a restore without network keeps the cached library. */
 snprintf(s->status.steamid,sizeof(s->status.steamid),"%llu",(unsigned long long)s->steamid);if(s->status.state!=7){s->retries=0;s->retry_deadline=np_milliseconds()+240000;s->next_retry=np_milliseconds()+5000;}s->status.state=7;int rc=logon(s);if(rc&&s->status.state==8)invalid(s);return rc;}
int steam_native_poll(SteamNative *s){
 if(!s)return STEAM_IO_LIMIT;if(s->status.state==8){invalid(s);return STEAM_IO_PROTOCOL;}uint64_t now=np_milliseconds();if(s->status.state==1){if(now>=s->qr_deadline){steam_native_cancel(s);s->status.state=6;return 0;}if(now<s->next_poll)return 0;s->next_poll=now+s->status.poll_ms;
  unsigned char request[160];SteamWriter w;sw_init(&w,request,sizeof(request));sw_var(&w,1,s->client_id);sw_bytes(&w,2,s->request_id,s->request_size);SteamSlice reply;int result;int rc=steam_cm_request(s->cm,9804,(SteamSlice){request,w.size},"Authentication.PollAuthSessionStatus#1",10000,&reply,&result);if(rc)return rc;s->status.result=result;
  if(result!=1){steam_native_cancel(s);s->status.result=result;s->status.state=result==9?4:result==27?6:9;return 0;}
  uint64_t next=0;if(sr_u64(reply,1,&next)<0)return STEAM_IO_PROTOCOL;if(next)s->client_id=next;
  char challenge[256]={0};int changed=sr_string(reply,2,challenge,sizeof(challenge));if(changed<0)return STEAM_IO_PROTOCOL;if(changed){if(!steam_qr_uri_valid(challenge))return STEAM_IO_PROTOCOL;memcpy(s->status.challenge,challenge,sizeof(challenge));}steam_secure_zero(challenge,sizeof(challenge));
  char token[STEAM_TOKEN_MAX+1]={0};int got=sr_string(reply,3,token,sizeof(token));if(got<0)return STEAM_IO_PROTOCOL;if(got){uint64_t id;if(steam_native_token_identity(token,&id)){steam_secure_zero(token,sizeof(token));invalid(s);return STEAM_IO_PROTOCOL;}memcpy(s->token,token,sizeof(token));steam_secure_zero(token,sizeof(token));s->steamid=id;s->status.state=2;if(s->hooks)s->hooks->session(s,NATIVE_QR,reply);rc=logon(s);if(rc&&s->status.state==8)invalid(s);else if(rc)steam_native_interrupt(s);/* approved token: bounded reconnect, never a stuck state 2 */return rc;}return 0;
 }
 /* Reconnecting keeps the saved session (offline play) and retries 5/10/20 s, then every 60 s, until Steam answers
  * or refuses the token (state 8). */
 if(s->status.state==7){if(now<s->next_retry)return 0;if(s->retries<3)++s->retries;int rc=steam_native_reconnect(s);if(rc&&s->status.state!=8){s->status.state=7;s->next_retry=np_milliseconds()+(s->retries>=3?60000u:(5000u<<(s->retries-1)));}return rc;}
 if(s->status.state==3){if(now-s->last_renewal>=86400000){int renew=steam_native_renew(s);if(renew&&s->status.state==8)return renew;if(renew)goto reconnect;}if(now-s->last_heartbeat>=(uint64_t)s->heartbeat*1000){int rc=steam_cm_send(s->cm,703,(SteamSlice){0},0,NULL);if(rc)goto reconnect;s->last_heartbeat=now;}
  for(unsigned i=0;i<64;++i){int rc=steam_cm_poll(s->cm);if(rc<0)goto reconnect;if(!rc)break;if(s->status.state==8){invalid(s);return STEAM_IO_PROTOCOL;}}
  if(s->logged_on<0){if(s->status.state==8){invalid(s);return 0;}goto reconnect;}
  if(s->hooks&&s->hooks->flush(s))goto reconnect;
  persist(s);return 0;
 }
 return 0;
 reconnect:steam_native_interrupt(s);return STEAM_IO_ERROR;
}
void steam_native_status(const SteamNative *s,SteamNativeStatus *out){*out=s?s->status:(SteamNativeStatus){0};}
int steam_native_logout(SteamNative *s){
 /* A durable local marker fences restore until credential/metadata cleanup
  * finishes. A live CM receives ClientLogOff; other devices are unaffected. */
 discard_request(s);int error=0;if(s->store_enabled)error=steam_session_store_begin_logout(s->store_directory);
 lifecycle(s,NATIVE_LOGOUT);
 if(s->cm&&s->logged_on==1)(void)steam_cm_send(s->cm,706,(SteamSlice){0},0,NULL);steam_native_cancel(s);s->status.state=0;s->restore_checked=1;steam_secure_zero(s->saved_digest,sizeof(s->saved_digest));
 if(s->store_enabled){if(steam_session_store_clear_credentials(s->store_directory))error=-1;s->store_state=STEAM_STORE_PENDING;}
 return error?STEAM_IO_ERROR:0;
}

/* A cancelled/failed read can have consumed part of a WebSocket frame. Never
 * reuse that transport. Retain only a validated RAM credential for recovery. */
void steam_native_interrupt(SteamNative *s){
 if(!s)return;steam_native_disconnect(s);uint64_t now=np_milliseconds();s->status.state=s->token[0]?7:5;s->retries=0;s->next_retry=now+5000;s->retry_deadline=now+240000;
}
static int renew(SteamNative *s);
int steam_native_renew(SteamNative *s){int rc=renew(s);if(s)steam_cm_forget_reply(s->cm);return rc;}
static int renew(SteamNative *s){
 if(!s||s->status.state!=3||s->logged_on!=1)return STEAM_IO_PROTOCOL;
 unsigned char body[STEAM_TOKEN_MAX+64];SteamWriter w;sw_init(&w,body,sizeof(body));sw_string(&w,1,s->token);sw_fixed(&w,2,s->steamid);sw_var(&w,3,1);
 SteamSlice reply;int result=2;int rc=steam_cm_request(s->cm,151,(SteamSlice){body,w.size},"Authentication.GenerateAccessTokenForApp#1",10000,&reply,&result);steam_secure_zero(body,sizeof(body));
 s->last_renewal=np_milliseconds();if(rc)return rc;if(result!=1){if(auth_error(result))invalid(s);return STEAM_IO_PROTOCOL;}
 char replacement[STEAM_TOKEN_MAX+1]={0};int got=sr_string(reply,2,replacement,sizeof(replacement));
 if(got<0)return STEAM_IO_PROTOCOL;
 if(got){uint64_t id;if(steam_native_token_identity(replacement,&id)||id!=s->steamid){steam_secure_zero(replacement,sizeof(replacement));return STEAM_IO_PROTOCOL;}steam_secure_zero(s->token,sizeof(s->token));memcpy(s->token,replacement,strlen(replacement)+1);}
 steam_secure_zero(replacement,sizeof(replacement));persist(s);return 0;
}
