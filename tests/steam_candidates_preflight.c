/* SPDX-License-Identifier: GPL-3.0-or-later
 * Opt-in HOST-ONLY real-account preflight for task 39 (game candidates) and
 * task 41 (depot key / manifest on a real account). The credential arrives over
 * stdin, stays in RAM and is never printed or saved. stdout carries only public
 * app data (AppID, store name, sizes, file-name hints) and aggregates: never a
 * SteamID, token, depot key, request code, CDN host or manifest GID. */
#include "steam_native_internal.h"
#include "steam_depot.h"
#include "steam_manifest.h"
#include "steam_vdf.h"
#include "memory_budget.h"
#include "net_platform.h"
#include "diagnostics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_GAMES 6000u
#define PICK 5u
#define MANIFEST_LIMIT (8u*1024u*1024u)
static int failed_stage,failed_error;
void diag_emit(diag_event e,int result,int error){if(e==DIAG_DEPOT_FAILED){failed_stage=result;failed_error=error;}}

typedef struct {
 uint32_t appid;char name[257];int parsed,single,multi,controller,deck,launch_windows,dlc_depots;unsigned depots;uint64_t size,download;unsigned arch;char exe[260];char drm[128];
} Game;
typedef struct {Game *games;size_t count;const ContractApp *apps;size_t app_count;SteamAppInstallInfo *info;Game *current;} Scan;

static void json_str(const char *s){putchar('"');for(const unsigned char *c=(const unsigned char *)s;*c;++c){if(*c=='"'||*c=='\\')printf("\\%c",*c);else if(*c<32)printf("\\u%04x",*c);else putchar(*c);}putchar('"');}
static int owned_app(void *ctx,uint32_t appid){Scan *s=ctx;size_t lo=0,hi=s->app_count;while(lo<hi){size_t mid=lo+(hi-lo)/2;if(s->apps[mid].appid<appid)lo=mid+1;else hi=mid;}return lo<s->app_count&&s->apps[lo].appid==appid;}
static int extras(void *ctx,int event,const SteamVdfNode *n){
 Game *g=ctx;if(event!=STEAM_VDF_VALUE||n->depth<2||!steam_vdf_key(n->path[1],"common"))return 0;
 if(n->depth==3&&steam_vdf_key(n->path[2],"category")){if(steam_vdf_key(n->key,"category_2"))g->single=1;if(steam_vdf_key(n->key,"category_1")||steam_vdf_key(n->key,"category_49"))g->multi=1;if(steam_vdf_key(n->key,"category_28"))g->controller=2;else if(steam_vdf_key(n->key,"category_18")&&g->controller<1)g->controller=1;}
 if(n->depth==2&&steam_vdf_key(n->key,"controller_support")){if(steam_vdf_key(n->value,"full"))g->controller=2;else if(steam_vdf_key(n->value,"partial")&&g->controller<1)g->controller=1;}
 if(n->depth==3&&steam_vdf_key(n->path[2],"steam_deck_compatibility")&&steam_vdf_key(n->key,"category"))g->deck=atoi(n->value);
 return 0;
}
static int drm_hint(void *ctx,int event,const SteamVdfNode *n){
 Game *g=ctx;if(event!=STEAM_VDF_VALUE||g->drm[0])return 0;char key[96];size_t k=0;for(const char *c=n->key;*c&&k+1<sizeof(key);++c)key[k++]=(char)(*c>='A'&&*c<='Z'?*c+32:*c);key[k]=0;
 if(strstr(key,"drm")||strstr(key,"anticheat")||strstr(key,"anti_cheat")){size_t i=0;for(const char *c=n->value;*c&&i+1<sizeof(g->drm);++c)g->drm[i++]=(unsigned char)*c<32?' ':*c;g->drm[i]=0;}
 return 0;
}
static void summarize(Scan *sc,Game *g,const unsigned char *text,size_t size){
 SteamAppInstallInfo *in=sc->info;if(steam_appinfo_parse(text,size,g->appid,in))return;g->parsed=1;
 (void)steam_vdf_walk((SteamSlice){text,size},4096,extras,g);(void)steam_vdf_walk((SteamSlice){text,size},4096,drm_hint,g);
 uint32_t picked[STEAM_APPINFO_DEPOTS];int n=steam_depot_select(in,"english",owned_app,sc,picked,STEAM_APPINFO_DEPOTS);if(n<0)n=0;
 for(int i=0;i<n;++i){const SteamDepotInfo *d=&in->depots[picked[i]];g->size+=d->size;g->download+=d->download;g->arch|=d->arch==64?2:d->arch==32?1:4;if(d->dlc_appid)++g->dlc_depots;}
 g->depots=(unsigned)n;
 for(uint32_t i=0;i<in->launch_count;++i){const SteamLaunchOption *l=&in->launch[i];if(l->os_windows||!l->os_other){++g->launch_windows;if(!g->exe[0]||l->is_default)memcpy(g->exe,l->executable,sizeof(g->exe));}}
}
static int scan_part(void *ctx,uint32_t id,int state,uint64_t change,SteamSlice buffer){
 Scan *sc=ctx;(void)change;for(size_t i=0;i<sc->count;++i)if(sc->games[i].appid==id){if(state==STEAM_PICS_FOUND)summarize(sc,&sc->games[i],buffer.data,buffer.size);return 0;}
 return STEAM_IO_PROTOCOL;
}
/* Hints from file names only; real engine/API detection is task 51 (PE imports). */
enum {H_STEAM_API=1,H_STEAM_API64=2,H_UNITY=4,H_IL2CPP=8,H_MONO=16,H_UNREAL=32,H_D3D12=64,H_D3D11=128,H_D3D9=256,H_VULKAN=512,H_OPENGL=1024,H_SDL=2048,H_XNA=4096,H_FNA=8192,H_GODOT=16384,H_GAMEMAKER=32768,H_NWJS=65536,H_EAC=131072,H_BATTLEYE=262144,H_DOTNET=524288,H_RENPY=1048576,H_RPGMAKER=2097152};
static const char *hint_names[]={"steam_api","steam_api64","Unity","Unity IL2CPP","Mono","Unreal","D3D12","D3D11","D3D9","Vulkan","OpenGL","SDL2","XNA","FNA","Godot","GameMaker","NW.js/CEF","EasyAntiCheat","BattlEye",".NET","Ren'Py","RPG Maker"};
static unsigned file_hints(const char *path){
 char low[1025];size_t n=0;for(const char *c=path;*c&&n<1024;++c)low[n++]=(char)(*c>='A'&&*c<='Z'?*c+32:*c);low[n]=0;
 const char *base=strrchr(low,'/');base=base?base+1:low;unsigned h=0;size_t bl=strlen(base);
#define IS(x) (!strcmp(base,x))
#define ENDS(x) (bl>=strlen(x)&&!strcmp(base+bl-strlen(x),x))
 if(IS("steam_api.dll"))h|=H_STEAM_API;if(IS("steam_api64.dll"))h|=H_STEAM_API64;if(IS("unityplayer.dll"))h|=H_UNITY;if(IS("gameassembly.dll"))h|=H_IL2CPP;
 if(strstr(low,"monobleedingedge/")||IS("mono-2.0-bdwgc.dll")||IS("mono.dll"))h|=H_MONO;if(strstr(low,"engine/binaries/")||ENDS("-shipping.exe")||ENDS(".uproject"))h|=H_UNREAL;
 if(IS("d3d12core.dll")||strstr(low,"d3d12/"))h|=H_D3D12;if(IS("d3dcompiler_47.dll")||IS("d3dcompiler_46.dll"))h|=H_D3D11;if(!strncmp(base,"d3dx9_",6)||IS("d3d9.dll"))h|=H_D3D9;
 if(IS("vulkan-1.dll"))h|=H_VULKAN;if(IS("opengl32.dll")||IS("glew32.dll")||IS("libepoxy-0.dll"))h|=H_OPENGL;if(IS("sdl2.dll")||IS("sdl3.dll"))h|=H_SDL;
 if(IS("microsoft.xna.framework.dll")||IS("microsoft.xna.framework.game.dll"))h|=H_XNA;if(IS("fna.dll")||IS("monogame.framework.dll"))h|=H_FNA;
 if(ENDS(".pck"))h|=H_GODOT;if(IS("data.win"))h|=H_GAMEMAKER;if(IS("nw.dll")||IS("libcef.dll")||IS("nw.exe"))h|=H_NWJS;
 if(strstr(low,"easyanticheat"))h|=H_EAC;if(strstr(low,"battleye"))h|=H_BATTLEYE;if(ENDS(".runtimeconfig.json")||IS("mscorlib.dll"))h|=H_DOTNET;
 if(strstr(low,"renpy/"))h|=H_RENPY;if(ENDS(".rgss3a")||ENDS(".rgssad")||!strncmp(base,"rgss",4))h|=H_RPGMAKER;
#undef IS
#undef ENDS
 return h;
}
static int lower_cmp(const char *a,const char *b){for(;;++a,++b){int x=*a>='A'&&*a<='Z'?*a+32:*a,y=*b>='A'&&*b<='Z'?*b+32:*b;if(x!=y)return x<y?-1:1;if(!x)return 0;}}
typedef struct {int ok,status,manifest_rc,key_rc,key_eresult,code_rc,code_eresult,owns,attempts;unsigned files,dirs,links,collisions,max_path;uint64_t bytes,chunks,max_chunk,max_compressed,body,ms;unsigned hints;char exes[6][128];unsigned exe_count;} DepotResult;
static void manifest_stats(const SteamManifest *m,DepotResult *r){
 r->files=r->dirs=r->links=0;r->chunks=m->chunk_count;r->bytes=m->total_original;
 for(uint32_t i=0;i<m->file_count;++i){const SteamManifestFile *f=&m->files[i];size_t len=strlen(f->name);if(len>r->max_path)r->max_path=(unsigned)len;
  if(f->flags&STEAM_FILE_DIRECTORY)++r->dirs;else if(f->flags&STEAM_FILE_SYMLINK)++r->links;else ++r->files;
  r->hints|=file_hints(f->name);
  size_t nl=strlen(f->name);if(nl>4&&!lower_cmp(f->name+nl-4,".exe")&&r->exe_count<6&&!strchr(f->name,'/')){snprintf(r->exes[r->exe_count++],128,"%s",f->name);}
  for(uint32_t k=0;k<f->chunk_count;++k){const SteamChunkRef *c=&m->chunks[f->chunk_first+k];if(c->size_original>r->max_chunk)r->max_chunk=c->size_original;if(c->size_compressed>r->max_compressed)r->max_compressed=c->size_compressed;}
  if(i&&!lower_cmp(m->files[i-1].name,f->name))++r->collisions; /* files are sorted case-insensitively */
 }
 if(!r->exe_count)for(uint32_t i=0;i<m->file_count&&r->exe_count<6;++i){size_t nl=strlen(m->files[i].name);if(nl>4&&!lower_cmp(m->files[i].name+nl-4,".exe"))snprintf(r->exes[r->exe_count++],128,"%s",m->files[i].name);}
}
static void depot_probe(SteamNative *s,atomic_int *cancelled,uint32_t appid,const SteamDepotInfo *d,const SteamCdnServer *servers,unsigned server_count,DepotResult *r){
 memset(r,0,sizeof(*r));r->manifest_rc=1;unsigned char key[32];int er=0;
 r->owns=steam_native_owns_depot(s,d->depot_id);
 r->key_rc=steam_native_depot_key(s,appid,d->depot_id,key,&er);r->key_eresult=er;if(r->key_rc)return;
 uint64_t gid=d->manifest_gid;uint32_t containing=d->depot_from_app?d->depot_from_app:appid;
 if(!gid&&d->depot_from_app){SteamAppInstallInfo *other=memory_alloc(sizeof(*other));if(other&&!steam_native_app_info(s,d->depot_from_app,other,&er))for(uint32_t i=0;i<other->depot_count;++i)if(other->depots[i].depot_id==d->depot_id)gid=other->depots[i].manifest_gid;memory_free(other);}
 if(!gid){r->code_rc=STEAM_IO_NOT_FOUND;steam_secure_zero(key,32);return;}
 uint64_t code=0;r->code_rc=steam_native_manifest_code(s,containing,d->depot_id,gid,NULL,&code,&er);r->code_eresult=er;if(r->code_rc){steam_secure_zero(key,32);return;}
 char path[160];snprintf(path,sizeof(path),"/depot/%u/manifest/%llu/5/%llu",d->depot_id,(unsigned long long)gid,(unsigned long long)code);
 for(unsigned i=0;i<server_count&&r->attempts<3;++i){if(!servers[i].https)continue;++r->attempts;
  unsigned char *body=NULL;size_t size=0;int status=0;uint64_t start=np_milliseconds();int rc=steam_http_get(servers[i].vhost,path,MANIFEST_LIMIT,cancelled,&body,&size,&status);r->status=rc?rc:status;
  if(!rc&&status==200){SteamManifest m;r->body=size;r->manifest_rc=steam_manifest_parse(body,size,key,&m);r->ms=np_milliseconds()-start;
   if(!r->manifest_rc){r->ok=m.depot_id==d->depot_id&&m.gid==gid;if(r->ok)manifest_stats(&m,r);else r->manifest_rc=STEAM_IO_PROTOCOL;}steam_manifest_free(&m);memory_free(body);break;}
  memory_free(body);if(rc==STEAM_IO_LIMIT){r->manifest_rc=STEAM_IO_LIMIT;break;}
 }
 steam_secure_zero(key,32);steam_secure_zero(path,sizeof(path));code=0;(void)steam_native_poll(s);
}
static void depot_json(const SteamDepotInfo *d,const DepotResult *r){
 printf("{\"depot\":%u,\"size\":%llu,\"download\":%llu,\"arch\":%u,\"language\":",d->depot_id,(unsigned long long)d->size,(unsigned long long)d->download,d->arch);json_str(d->language);
 printf(",\"dlc\":%u,\"from_app\":%u,\"owns_package\":%d,\"key_rc\":%d,\"key_eresult\":%d,\"code_rc\":%d,\"code_eresult\":%d,\"http\":%d,\"attempts\":%d,\"manifest_rc\":%d,\"manifest_ok\":%s",d->dlc_appid,d->depot_from_app,r->owns,r->key_rc,r->key_eresult,r->code_rc,r->code_eresult,r->status,r->attempts,r->manifest_rc,r->ok?"true":"false");
 if(r->ok){printf(",\"manifest_bytes\":%llu,\"fetch_ms\":%llu,\"files\":%u,\"dirs\":%u,\"symlinks\":%u,\"case_collisions\":%u,\"max_path\":%u,\"bytes\":%llu,\"chunks\":%llu,\"max_chunk\":%llu,\"max_chunk_compressed\":%llu,\"hints\":[",
  (unsigned long long)r->body,(unsigned long long)r->ms,r->files,r->dirs,r->links,r->collisions,r->max_path,(unsigned long long)r->bytes,(unsigned long long)r->chunks,(unsigned long long)r->max_chunk,(unsigned long long)r->max_compressed);
  int first=1;for(unsigned i=0;i<sizeof(hint_names)/sizeof(*hint_names);++i)if(r->hints&(1u<<i)){if(!first)putchar(',');first=0;json_str(hint_names[i]);}
  printf("],\"top_exes\":[");for(unsigned i=0;i<r->exe_count;++i){if(i)putchar(',');json_str(r->exes[i]);}printf("]");}
 printf("}");
}
static int by_size(const void *a,const void *b){const Game *x=a,*y=b;return x->size<y->size?-1:x->size>y->size;}
int main(void){
 atomic_int cancelled;atomic_init(&cancelled,0);SteamNative *s=steam_native_create(&cancelled);if(!s)return 2;
 size_t n=fread(s->token,1,STEAM_TOKEN_MAX+1,stdin);if(!n||n>STEAM_TOKEN_MAX){steam_native_destroy(s);return 2;}s->token[n]=0;
 int login=steam_native_token_identity(s->token,&s->steamid);if(!login)login=steam_native_reconnect(s);
 MetadataSnapshot data={0};int catalog=login?STEAM_IO_PROTOCOL:steam_native_catalog(s,&data);
 Scan sc={.apps=data.apps,.app_count=data.count};sc.games=calloc(MAX_GAMES,sizeof(Game));sc.info=memory_alloc(sizeof(SteamAppInstallInfo));
 int scan_rc=0;size_t batches=0;
 if(!catalog&&sc.games&&sc.info){
  for(uint32_t i=0;i<data.count&&sc.count<MAX_GAMES;++i)if(data.apps[i].app_type==0){Game *g=&sc.games[sc.count++];g->appid=data.apps[i].appid;memcpy(g->name,data.apps[i].name,sizeof(g->name));}
  for(size_t at=0;at<sc.count&&!scan_rc;at+=STEAM_PICS_BATCH){
   size_t k=sc.count-at<STEAM_PICS_BATCH?sc.count-at:STEAM_PICS_BATCH;uint32_t ids[STEAM_PICS_BATCH];uint64_t tokens[STEAM_PICS_BATCH];unsigned char denied[STEAM_PICS_BATCH];
   for(size_t i=0;i<k;++i)ids[i]=sc.games[at+i].appid;
   scan_rc=steam_pics_access_tokens(s,ids,k,tokens,denied);if(!scan_rc)scan_rc=steam_pics_product(s,0,ids,tokens,k,scan_part,&sc);++batches;
   steam_secure_zero(tokens,sizeof(tokens));
  }
 }
 size_t parsed=0,windows=0,single=0;for(size_t i=0;i<sc.count;++i){parsed+=sc.games[i].parsed;windows+=sc.games[i].depots>0;single+=sc.games[i].single;}
 /* Candidates: smallest single-player games with Windows content <= 8 GiB. */
 Game *pool=calloc(sc.count?sc.count:1,sizeof(Game));size_t pn=0;
 for(int relax=0;relax<2&&pn<3;++relax){pn=0;for(size_t i=0;i<sc.count;++i){Game *g=&sc.games[i];if(g->depots&&g->size&&g->size<=(8ull<<30)&&(relax||(g->single&&!g->dlc_depots)))pool[pn++]=*g;}}
 qsort(pool,pn,sizeof(Game),by_size);
 printf("{\"login\":%d,\"catalog\":%d,\"apps\":%u,\"games\":%zu,\"scan_rc\":%d,\"scan_batches\":%zu,\"appinfo_parsed\":%zu,\"games_with_windows_depots\":%zu,\"single_player\":%zu,\"cell_known\":%s,\"candidates\":[",
  login,catalog,data.count,sc.count,scan_rc,batches,parsed,windows,single,s->cell_id?"true":"false");
 SteamCdnServer servers[STEAM_CDN_SERVERS_MAX];unsigned server_count=0;int servers_rc=STEAM_IO_ERROR;unsigned https_servers=0;
 if(!catalog&&!scan_rc&&pn){servers_rc=steam_native_cdn_servers(s,servers,STEAM_CDN_SERVERS_MAX,&server_count);for(unsigned i=0;i<server_count;++i)https_servers+=servers[i].https;}
 SteamAppInstallInfo *info=memory_alloc(sizeof(*info));
 for(size_t i=0;i<pn&&i<PICK&&info;++i){
  Game *g=&pool[i];int er=0;int rc=steam_native_app_info(s,g->appid,info,&er);if(i)putchar(',');
  printf("{\"appid\":%u,\"name\":",g->appid);json_str(g->name);
  printf(",\"appinfo_rc\":%d,\"windows_size\":%llu,\"windows_download\":%llu,\"single_player\":%d,\"multi_player\":%d,\"controller\":%d,\"deck\":%d,\"launch_windows\":%d,\"launch_exe\":",rc,(unsigned long long)g->size,(unsigned long long)g->download,g->single,g->multi,g->controller,g->deck,g->launch_windows);
  json_str(g->exe);printf(",\"drm_hint\":");json_str(g->drm);printf(",\"cloud\":%d,\"cloud_rules\":%u,\"launch_options\":[",rc?0:info->has_cloud,rc?0:info->cloud_count);
  for(uint32_t k=0;!rc&&k<info->launch_count;++k){const SteamLaunchOption *l=&info->launch[k];if(k)putchar(',');printf("{\"exe\":");json_str(l->executable);printf(",\"args\":");json_str(l->arguments);printf(",\"windows\":%d,\"other\":%d,\"arch\":%u,\"default\":%u,\"beta\":",l->os_windows,l->os_other,l->arch,l->is_default);json_str(l->beta_key);printf("}");}
  printf("],\"depots\":[");
  if(!rc&&!servers_rc){uint32_t picked[STEAM_APPINFO_DEPOTS];int count=steam_depot_select(info,"english",owned_app,&sc,picked,STEAM_APPINFO_DEPOTS);
   for(int k=0;k<count&&k<4;++k){DepotResult r;depot_probe(s,&cancelled,g->appid,&info->depots[picked[k]],servers,server_count,&r);if(k)putchar(',');depot_json(&info->depots[picked[k]],&r);}}
  printf("]}");fflush(stdout);(void)steam_native_poll(s);
 }
 printf("]");
 /* Task 41 DoD: a depot this account does not own must be refused. */
 static const uint32_t probes[][2]={{1091500,1091501},{292030,292031},{1245620,1245621},{271590,271591},{1174180,1174181},{489830,489831}};
 printf(",\"servers_rc\":%d,\"servers\":%u,\"https_servers\":%u,\"unowned_probe\":",servers_rc,server_count,https_servers);
 int probed=0;for(unsigned i=0;!catalog&&i<sizeof(probes)/sizeof(*probes)&&!probed;++i)if(!owned_app(&sc,probes[i][0])){
  unsigned char key[32];int er=0;int owns=steam_native_owns_depot(s,probes[i][1]);int rc=steam_native_depot_key(s,probes[i][0],probes[i][1],key,&er);
  int zero=1;for(int k=0;k<32;++k)if(key[k])zero=0;steam_secure_zero(key,32);probed=1;
  printf("{\"appid\":%u,\"depot\":%u,\"owns_package\":%d,\"key_rc\":%d,\"eresult\":%d,\"key_buffer_zero\":%s}",probes[i][0],probes[i][1],owns,rc,er,zero?"true":"false");
 }
 if(!probed)printf("null");
 printf(",\"depot_failed_stage\":%d,\"depot_failed_error\":%d",failed_stage,failed_error);
 memory_free(info);memory_free(sc.info);free(sc.games);free(pool);memory_free(data.family_allowed);memory_free(data.apps);
 steam_native_logout(s);steam_native_destroy(s);MemoryStats st;memory_stats(&st);
 printf(",\"managed_end\":%llu}\n",(unsigned long long)st.current);
 return login||catalog||st.current?1:0;
}
