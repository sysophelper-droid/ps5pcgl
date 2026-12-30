/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): My presets: named presets of game settings (presets.bin) | Moje presety: nazwane zestawy ustawień gry (presets.bin) */
#include "game_preset.h"
#include "diagnostics.h"
#include "game_id.h"
#include "memory_budget.h"
#include "private_store.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* presets.bin (little endian): "PS5PSET\0" @0, u32 version @8, u32 size @12, u32 CRC-32 (zlib) of the file with bytes
 * 16..19 zeroed @16, u32 next_id @20, u16 count @24, u16 link_count @26, then count x {u32 id, u8 name length, u16 record
 * length, name, GameProfile record (game_profile_encode, appid GAME_PRESET_RECORD_ID)}, then link_count x {u32 game,
 * u32 preset} sorted by game. Exchange file (.ps5pcgl): "PS5PCGLP" @0, u32 version @8, u32 size @12, u32 CRC @16 (same
 * rule), u8 kind @20, u8 name length @21, u16 record length @22, u32 game @24, name @28, record. */
static const unsigned char SET_MAGIC[8]={'P','S','5','P','S','E','T',0};
static const unsigned char FILE_MAGIC[8]={'P','S','5','P','C','G','L','P'};
enum {STAGE_COMMAND=20,STAGE_FOLLOWERS=33,STAGE_UNLINKED=34};

static uint32_t crc_update(uint32_t c,const unsigned char *p,size_t n){
 for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return c;
}
static uint32_t file_crc(const unsigned char *p,size_t n){static const unsigned char z[4]={0};return ~crc_update(crc_update(crc_update(0xFFFFFFFFu,p,16),z,4),p+20,n-20);}
static uint32_t le32(const unsigned char *b){return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static unsigned le16(const unsigned char *b){return (unsigned)b[0]|(unsigned)b[1]<<8;}
static void st32(unsigned char *b,uint32_t v){b[0]=(unsigned char)v;b[1]=(unsigned char)(v>>8);b[2]=(unsigned char)(v>>16);b[3]=(unsigned char)(v>>24);}
static void st16(unsigned char *b,unsigned v){b[0]=(unsigned char)v;b[1]=(unsigned char)(v>>8);}

/* ---------- settings ---------- */
#define COVERED_BITS ((uint32_t)(GAME_OVERRIDE_INPUT|GAME_OVERRIDE_GRAPHICS))
static void copy_controls(GameProfile *d,const GameProfile *s){
 d->input_mode=s->input_mode;d->preset=s->preset;d->mouse_stick=s->mouse_stick;d->deadzone=s->deadzone;d->trigger_deadzone=s->trigger_deadzone;
 d->rumble=s->rumble;d->mouse_speed=s->mouse_speed;memcpy(d->buttons,s->buttons,sizeof(d->buttons));memcpy(d->stick_keys,s->stick_keys,sizeof(d->stick_keys));
}
static void copy_rest(GameProfile *d,const GameProfile *s){
 d->ddraw=s->ddraw;d->runtime=s->runtime;d->cloud_off=s->cloud_off;if(d->cloud_off)d->cloud_on=0;   /* cloud_on: the game's own (sidecar; write_game keeps the editor's) */
 d->steam_mode=s->steam_mode;d->wine_debug=s->wine_debug;
 memcpy(d->wine_channels,s->wine_channels,sizeof(d->wine_channels));d->wine_channels[sizeof(d->wine_channels)-1]=0;
 d->trigger_rumble=s->trigger_rumble;d->trigger_resistance=s->trigger_resistance;d->light_bar=s->light_bar;d->input_switch=s->input_switch;
 d->switch_preset=s->switch_preset;d->language=s->language;
 /* runtime .19 settings (record version 12): not tied to one game, so a preset carries them */
 d->players=s->players;d->audio=s->audio;d->overlay=s->overlay;d->guard=s->guard;d->no_frame=s->no_frame;
 /* 1.4.4 "Wyjście 120 Hz": a preset carries 120 (the record's 1); its 0 is Domyślne or the game's own Wyłączone (sidecar), which stays */
 d->refresh=s->refresh==GAME_REFRESH_120?GAME_REFRESH_120:d->refresh==GAME_REFRESH_OFF?GAME_REFRESH_OFF:GAME_REFRESH_DEFAULT;
 d->children=s->children;d->dxvk=s->dxvk;d->d3dx=s->d3dx;   /* runtime .23 (record versions 13, 14), 1.2.8 (15) */
 /* runtime .37 fps_limit is not in a record (game_profile.h: the sidecar beside a game's own): a preset leaves it alone */
 /* 1.4.5 sud, cpu_cores ("<stem>.d.bin", one game's own): likewise */
 /* 1.4.6 pad_switch ("<stem>.h.bin"): likewise */
}
void game_preset_capture(GameProfile *settings,const GameProfile *p){
 if(!settings||!p)return;
 game_profile_init(settings,GAME_PRESET_RECORD_ID);
 settings->overrides=p->overrides&COVERED_BITS;
 if(p->overrides&GAME_OVERRIDE_INPUT)copy_controls(settings,p);
 if(p->overrides&GAME_OVERRIDE_GRAPHICS)settings->graphics=p->graphics;
 copy_rest(settings,p);
}
void game_preset_apply(GameProfile *p,const GameProfile *s){
 if(!p||!s)return;
 if(s->overrides&GAME_OVERRIDE_INPUT){copy_controls(p,s);p->overrides|=GAME_OVERRIDE_INPUT;}
 else game_profile_reset_overrides(p,GAME_OVERRIDE_INPUT);   /* back to the game's own default controls */
 if(s->overrides&GAME_OVERRIDE_GRAPHICS){p->graphics=s->graphics;p->overrides|=GAME_OVERRIDE_GRAPHICS;}
 else{p->overrides&=~(uint32_t)GAME_OVERRIDE_GRAPHICS;p->graphics=p->detected_valid?p->detected.graphics:GAME_GRAPHICS_AUTO;}
 copy_rest(p,s);
}
static int runtime_same(const GameRuntimeOptions *a,const GameRuntimeOptions *b){
 if(a->desktop_width!=b->desktop_width||a->desktop_height!=b->desktop_height||a->scaling!=b->scaling||a->view!=b->view||a->show_fps!=b->show_fps||
    a->cpu!=b->cpu||a->thread_scheduling!=b->thread_scheduling||a->shared_input!=b->shared_input||a->fast_clock!=b->fast_clock||a->env_count!=b->env_count)return 0;
 for(unsigned i=0;i<a->env_count&&i<GAME_PROFILE_ENV;++i)if(strncmp(a->env[i],b->env[i],GAME_PROFILE_ENV_ENTRY))return 0;
 return 1;
}
int game_preset_same(const GameProfile *s,const GameProfile *p){
 if(!s||!p)return 0;
 if((s->overrides&COVERED_BITS)!=(p->overrides&COVERED_BITS))return 0;
 if((s->overrides&GAME_OVERRIDE_INPUT)&&(s->input_mode!=p->input_mode||s->preset!=p->preset||s->mouse_stick!=p->mouse_stick||s->deadzone!=p->deadzone||
    s->trigger_deadzone!=p->trigger_deadzone||s->rumble!=p->rumble||s->mouse_speed!=p->mouse_speed||memcmp(s->buttons,p->buttons,sizeof(s->buttons))||
    memcmp(s->stick_keys,p->stick_keys,sizeof(s->stick_keys))))return 0;
 if((s->overrides&GAME_OVERRIDE_GRAPHICS)&&s->graphics!=p->graphics)return 0;
 return s->ddraw==p->ddraw&&runtime_same(&s->runtime,&p->runtime)&&s->cloud_off==p->cloud_off&&s->steam_mode==p->steam_mode&&s->wine_debug==p->wine_debug&&
  !strncmp(s->wine_channels,p->wine_channels,sizeof(s->wine_channels))&&s->trigger_rumble==p->trigger_rumble&&s->trigger_resistance==p->trigger_resistance&&
  s->light_bar==p->light_bar&&s->input_switch==p->input_switch&&s->switch_preset==p->switch_preset&&s->language==p->language&&
  s->players==p->players&&s->audio==p->audio&&(s->refresh==GAME_REFRESH_120)==(p->refresh==GAME_REFRESH_120)&&s->overlay==p->overlay&&s->guard==p->guard&&s->no_frame==p->no_frame&&
  s->children==p->children&&s->dxvk==p->dxvk&&s->d3dx==p->d3dx;
}
static int utf8_ok(const char *s,size_t n){
 for(size_t i=0;i<n;){
  unsigned char c=(unsigned char)s[i];
  if(c<0x80){if(c<0x20||c==0x7f)return 0;++i;continue;}
  size_t k;uint32_t cp;
  if(c>=0xC2&&c<=0xDF){k=1;cp=c&0x1Fu;}else if(c>=0xE0&&c<=0xEF){k=2;cp=c&0x0Fu;}else if(c>=0xF0&&c<=0xF4){k=3;cp=c&0x07u;}else return 0;
  if(k>n-i-1)return 0;
  for(size_t j=1;j<=k;++j){unsigned char x=(unsigned char)s[i+j];if((x&0xC0)!=0x80)return 0;cp=cp<<6|(x&0x3Fu);}
  if((k==2&&cp<0x800)||(k==3&&(cp<0x10000||cp>0x10FFFF))||(cp>=0xD800&&cp<=0xDFFF)||(cp>=0x80&&cp<0xA0))return 0;
  i+=k+1;
 }
 return 1;
}
int game_preset_name_clean(const char *in,char out[GAME_PRESET_NAME]){
 if(out)out[0]=0;
 if(!in||!out){errno=EINVAL;return -1;}
 size_t n=strnlen(in,4096),a=0;
 while(a<n&&in[a]==' ')++a;
 while(n>a&&in[n-1]==' ')--n;
 if(n==a||n-a>=GAME_PRESET_NAME||!utf8_ok(in+a,n-a)){errno=EINVAL;return -1;}
 memcpy(out,in+a,n-a);out[n-a]=0;return 0;
}

/* ---------- the set ---------- */
void game_preset_set_init(GamePresetSet *set){if(set){memset(set,0,sizeof(*set));set->next_id=1;}}
int game_preset_index(const GamePresetSet *set,uint32_t id){
 if(set&&id)for(uint32_t i=0;i<set->count&&i<GAME_PRESET_MAX;++i)if(set->presets[i].id==id)return (int)i;
 return -1;
}
static int name_fold_equal(const char *a,const char *b){
 for(;*a&&*b;++a,++b){int x=*a>='A'&&*a<='Z'?*a|32:*a,y=*b>='A'&&*b<='Z'?*b|32:*b;if(x!=y)return 0;}
 return !*a&&!*b;
}
static int name_taken(const GamePresetSet *set,const char *name,uint32_t except){
 for(uint32_t i=0;i<set->count&&i<GAME_PRESET_MAX;++i)if(set->presets[i].id!=except&&name_fold_equal(set->presets[i].name,name))return 1;
 return 0;
}
int game_preset_add(GamePresetSet *set,const char *name,const GameProfile *profile,uint32_t *id){
 char clean[GAME_PRESET_NAME];
 if(id)*id=0;
 if(!set||!profile||game_preset_name_clean(name,clean)){errno=EINVAL;return -1;}
 if(name_taken(set,clean,0)){errno=EEXIST;return -1;}
 if(set->count>=GAME_PRESET_MAX||!set->next_id||set->next_id>=0x7fffffffu){errno=ENOSPC;return -1;}
 GamePreset *p=&set->presets[set->count];
 memset(p,0,sizeof(*p));p->id=set->next_id++;memcpy(p->name,clean,sizeof(clean));game_preset_capture(&p->settings,profile);
 ++set->count;if(id)*id=p->id;
 return 0;
}
/* Cuts s to at most max bytes without splitting a UTF-8 sequence. */
static size_t utf8_cut(const char *s,size_t max){size_t n=strlen(s);if(n<=max)return n;n=max;while(n&&((unsigned char)s[n]&0xC0)==0x80)--n;return n;}
int game_preset_unique_name(const GamePresetSet *set,const char *name,char out[GAME_PRESET_NAME]){
 char clean[GAME_PRESET_NAME];
 if(!set||game_preset_name_clean(name,clean)){if(out)out[0]=0;errno=EINVAL;return -1;}
 if(!name_taken(set,clean,0)){memcpy(out,clean,sizeof(clean));return 0;}
 for(unsigned k=2;k<100;++k){
  char tail[8];int t=snprintf(tail,sizeof(tail)," (%u)",k);
  size_t n=utf8_cut(clean,GAME_PRESET_NAME-1u-(size_t)t);
  memcpy(out,clean,n);memcpy(out+n,tail,(size_t)t+1u);
  if(!name_taken(set,out,0))return 0;
 }
 out[0]=0;errno=EEXIST;return -1;
}
int game_preset_rename(GamePresetSet *set,uint32_t id,const char *name){
 char clean[GAME_PRESET_NAME];int at=game_preset_index(set,id);
 if(at<0){errno=ENOENT;return -1;}
 if(game_preset_name_clean(name,clean)){errno=EINVAL;return -1;}
 if(name_taken(set,clean,id)){errno=EEXIST;return -1;}
 memcpy(set->presets[at].name,clean,sizeof(clean));return 0;
}
int game_preset_update(GamePresetSet *set,uint32_t id,const GameProfile *profile){
 int at=game_preset_index(set,id);
 if(at<0||!profile){errno=ENOENT;return -1;}
 game_preset_capture(&set->presets[at].settings,profile);return 0;
}
static void unlink_preset(GamePresetSet *set,uint32_t id){
 uint32_t w=0;for(uint32_t i=0;i<set->link_count&&i<GAME_PRESET_LINKS;++i)if(set->links[i].preset!=id)set->links[w++]=set->links[i];
 set->link_count=w;
}
int game_preset_delete(GamePresetSet *set,uint32_t id){
 int at=game_preset_index(set,id);
 if(at<0){errno=ENOENT;return -1;}
 memmove(&set->presets[at],&set->presets[at+1],sizeof(GamePreset)*(set->count-(uint32_t)at-1u));
 --set->count;memset(&set->presets[set->count],0,sizeof(GamePreset));
 unlink_preset(set,id);return 0;
}
static int link_at(const GamePresetSet *set,uint32_t game,uint32_t *pos){
 uint32_t lo=0,hi=set->link_count<GAME_PRESET_LINKS?set->link_count:GAME_PRESET_LINKS;
 while(lo<hi){uint32_t mid=(lo+hi)/2;if(set->links[mid].game<game)lo=mid+1;else hi=mid;}
 *pos=lo;return lo<set->link_count&&set->links[lo].game==game;
}
int game_preset_link(GamePresetSet *set,uint32_t game,uint32_t id){
 if(!set||!game_id_valid(game)){errno=EINVAL;return -1;}
 if(id&&game_preset_index(set,id)<0){errno=ENOENT;return -1;}
 uint32_t at;int found=link_at(set,game,&at);
 if(!id){if(found){memmove(&set->links[at],&set->links[at+1],sizeof(GamePresetLink)*(set->link_count-at-1u));--set->link_count;}return 0;}
 if(found){set->links[at].preset=id;return 0;}
 if(set->link_count>=GAME_PRESET_LINKS){errno=ENOSPC;return -1;}
 memmove(&set->links[at+1],&set->links[at],sizeof(GamePresetLink)*(set->link_count-at));
 set->links[at]=(GamePresetLink){game,id};++set->link_count;return 0;
}
uint32_t game_preset_linked(const GamePresetSet *set,uint32_t game){uint32_t at;return set&&link_at(set,game,&at)?set->links[at].preset:0;}
unsigned game_preset_followers(const GamePresetSet *set,uint32_t id,uint32_t *out,unsigned capacity){
 unsigned n=0;
 for(uint32_t i=0;set&&id&&i<set->link_count&&i<GAME_PRESET_LINKS;++i)if(set->links[i].preset==id){if(out&&n<capacity)out[n]=set->links[i].game;++n;}
 return n;
}
int game_preset_set_encode(const GamePresetSet *set,unsigned char *out,size_t capacity,size_t *size){
 if(!set||!out||!size||capacity<28||set->count>GAME_PRESET_MAX||set->link_count>GAME_PRESET_LINKS){errno=EINVAL;return -1;}
 memcpy(out,SET_MAGIC,8);st32(out+8,GAME_PRESET_SET_VERSION);st32(out+20,set->next_id);st16(out+24,set->count);st16(out+26,set->link_count);
 size_t at=28;
 for(uint32_t i=0;i<set->count;++i){
  const GamePreset *p=&set->presets[i];size_t len=strnlen(p->name,GAME_PRESET_NAME),rec=0;
  if(!p->id||p->id>=set->next_id||!len||len>=GAME_PRESET_NAME||capacity-at<7+len){errno=EINVAL;return -1;}
  if(game_profile_encode(&p->settings,out+at+7+len,capacity-at-7-len,&rec)||rec>0xffff){errno=EINVAL;return -1;}
  st32(out+at,p->id);out[at+4]=(unsigned char)len;st16(out+at+5,(unsigned)rec);memcpy(out+at+7,p->name,len);at+=7+len+rec;
 }
 for(uint32_t i=0;i<set->link_count;++i){
  if(capacity-at<8||(i&&set->links[i].game<=set->links[i-1].game)){errno=EINVAL;return -1;}
  st32(out+at,set->links[i].game);st32(out+at+4,set->links[i].preset);at+=8;
 }
 st32(out+12,(uint32_t)at);st32(out+16,0);st32(out+16,file_crc(out,at));*size=at;return 0;
}
int game_preset_set_decode(const unsigned char *d,size_t size,GamePresetSet *set){
 if(!set){errno=EINVAL;return -1;}
 game_preset_set_init(set);
 if(!d||size<28||memcmp(d,SET_MAGIC,8)){errno=EINVAL;return -1;}
 if(le32(d+8)>GAME_PRESET_SET_VERSION){errno=ENOTSUP;return -1;}
 if(!le32(d+8)||le32(d+12)!=size||file_crc(d,size)!=le32(d+16)){errno=EINVAL;return -1;}
 uint32_t next=le32(d+20);unsigned count=le16(d+24),links=le16(d+26);size_t at=28;
 if(!next||count>GAME_PRESET_MAX||links>GAME_PRESET_LINKS)goto bad;
 set->next_id=next;
 for(unsigned i=0;i<count;++i){
  if(size-at<7)goto bad;
  uint32_t id=le32(d+at);size_t len=d[at+4],rec=le16(d+at+5);
  if(!id||id>=next||!len||len>=GAME_PRESET_NAME||size-at-7<len+rec)goto bad;
  GamePreset *p=&set->presets[i];p->id=id;memcpy(p->name,d+at+7,len);p->name[len]=0;
  char clean[GAME_PRESET_NAME];
  if(game_preset_name_clean(p->name,clean)||strcmp(clean,p->name)||game_preset_index(set,id)>=0)goto bad;
  if(game_profile_decode(d+at+7+len,rec,&p->settings)||p->settings.appid!=GAME_PRESET_RECORD_ID)goto bad;
  set->count=i+1;at+=7+len+rec;
 }
 for(unsigned i=0;i<links;++i){
  if(size-at<8)goto bad;
  uint32_t g=le32(d+at),p=le32(d+at+4);
  if(!game_id_valid(g)||game_preset_index(set,p)<0||(i&&g<=set->links[i-1].game))goto bad;
  set->links[i]=(GamePresetLink){g,p};set->link_count=i+1;at+=8;
 }
 if(at!=size)goto bad;
 return 0;
bad:game_preset_set_init(set);errno=EINVAL;return -1;
}

/* ---------- exchange files ---------- */
void game_preset_capture_game(GameProfile *s,const GameProfile *p){
 const uint32_t launch=GAME_OVERRIDE_EXECUTABLE|GAME_OVERRIDE_ARGUMENTS|GAME_OVERRIDE_WORKING_DIR;
 if(!s||!p)return;
 game_preset_capture(s,p);
 s->overrides|=p->overrides&launch;
 if(p->overrides&GAME_OVERRIDE_EXECUTABLE){memcpy(s->executable,p->executable,sizeof(s->executable));s->arch=p->arch;}
 if(p->overrides&GAME_OVERRIDE_ARGUMENTS)memcpy(s->arguments,p->arguments,sizeof(s->arguments));
 if(p->overrides&GAME_OVERRIDE_WORKING_DIR)memcpy(s->working_dir,p->working_dir,sizeof(s->working_dir));
}
void game_preset_apply_game(GameProfile *p,const GameProfile *s){
 if(!p||!s)return;
 if(s->overrides&GAME_OVERRIDE_EXECUTABLE)(void)game_profile_set_executable(p,s->executable,s->arch);
 if(s->overrides&GAME_OVERRIDE_ARGUMENTS)(void)game_profile_set_arguments(p,s->arguments);
 if(s->overrides&GAME_OVERRIDE_WORKING_DIR)(void)game_profile_set_working_dir(p,s->working_dir);
}
int game_preset_exchange_encode(const GamePresetExchange *x,unsigned char *out,size_t capacity,size_t *size){
 if(!x||!out||!size||capacity<28||(x->kind!=GAME_PRESET_FILE_PRESET&&x->kind!=GAME_PRESET_FILE_GAME)){errno=EINVAL;return -1;}
 size_t len=strnlen(x->name,GAME_PRESET_NAME),rec=0;char clean[GAME_PRESET_NAME];
 if(x->kind==GAME_PRESET_FILE_PRESET&&(game_preset_name_clean(x->name,clean)||strcmp(clean,x->name)||x->game)){errno=EINVAL;return -1;}
 if(x->kind==GAME_PRESET_FILE_GAME&&(len||!game_id_valid(x->game))){errno=EINVAL;return -1;}
 if(capacity-28<len||game_profile_encode(&x->settings,out+28+len,capacity-28-len,&rec)||rec>0xffff){errno=EINVAL;return -1;}
 memcpy(out,FILE_MAGIC,8);st32(out+8,GAME_PRESET_FILE_VERSION);out[20]=x->kind;out[21]=(unsigned char)len;st16(out+22,(unsigned)rec);
 st32(out+24,x->game);memcpy(out+28,x->name,len);
 size_t total=28+len+rec;st32(out+12,(uint32_t)total);st32(out+16,0);st32(out+16,file_crc(out,total));*size=total;return 0;
}
int game_preset_exchange_decode(const unsigned char *d,size_t size,GamePresetExchange *x){
 if(!d||!x||size<28||size>GAME_PRESET_FILE_MAX||memcmp(d,FILE_MAGIC,8)){errno=EINVAL;return -1;}
 if(le32(d+8)>GAME_PRESET_FILE_VERSION){errno=ENOTSUP;return -1;}
 if(!le32(d+8)||le32(d+12)!=size||file_crc(d,size)!=le32(d+16)){errno=EINVAL;return -1;}
 memset(x,0,sizeof(*x));
 size_t len=d[21],rec=le16(d+22);x->kind=d[20];x->game=le32(d+24);
 if(len>=GAME_PRESET_NAME||28+len+rec!=size)goto bad;
 memcpy(x->name,d+28,len);x->name[len]=0;
 if(x->kind==GAME_PRESET_FILE_PRESET){char clean[GAME_PRESET_NAME];if(x->game||game_preset_name_clean(x->name,clean)||strcmp(clean,x->name))goto bad;}
 else if(x->kind!=GAME_PRESET_FILE_GAME||len||!game_id_valid(x->game))goto bad;
 if(game_profile_decode(d+28+len,rec,&x->settings)||x->settings.appid!=GAME_PRESET_RECORD_ID)goto bad;
 return 0;
bad:memset(x,0,sizeof(*x));errno=EINVAL;return -1;
}
int game_preset_file_name(const GamePresetExchange *x,uint32_t preset_id,char *out,size_t capacity){
 char slug[GAME_PRESET_NAME]="";size_t n=0;int dash=0;
 if(!x||!out||!capacity){errno=EINVAL;return -1;}
 out[0]=0;
 if(x->kind==GAME_PRESET_FILE_GAME){
  char stem[GAME_ID_STEM_MAX];if(game_id_stem(x->game,stem,sizeof(stem))<0){errno=EINVAL;return -1;}
  int w=snprintf(out,capacity,"game-%s" GAME_PRESET_EXT,stem);if(w<0||(size_t)w>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}return 0;
 }
 for(const char *c=x->name;*c&&n<32;++c){
  char ch=*c>='A'&&*c<='Z'?(char)(*c|32):*c;
  if((ch>='a'&&ch<='z')||(ch>='0'&&ch<='9')){slug[n++]=ch;dash=0;}
  else if(n&&!dash){slug[n++]='-';dash=1;}
 }
 while(n&&slug[n-1]=='-')--n;
 slug[n]=0;
 int w=n?snprintf(out,capacity,"preset-%s" GAME_PRESET_EXT,slug):snprintf(out,capacity,"preset-%u" GAME_PRESET_EXT,(unsigned)preset_id);
 if(w<0||(size_t)w>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
 return 0;
}

/* ---------- store and files ---------- */
static int store_open(PrivateStore *s,const char *dir){
 if(!s||!dir||dir[0]!='/'){errno=EINVAL;return -1;}
 if(mkdir(dir,0700)&&errno!=EEXIST)return -1;
 return private_store_open(s,dir,"presets.lock");
}
int game_preset_store_load(const char *dir,GamePresetSet *set){
 PrivateStore s;
 if(!set){errno=EINVAL;return -1;}
 game_preset_set_init(set);
 if(store_open(&s,dir))return -1;
 unsigned char *buf=memory_alloc(GAME_PRESET_SET_FILE_MAX);size_t size=0;
 int rc=buf?private_store_read(&s,GAME_PRESET_SET_FILE,buf,GAME_PRESET_SET_FILE_MAX,&size):(errno=ENOMEM,-1),error=errno;
 private_store_close(&s);
 if(rc==0){rc=game_preset_set_decode(buf,size,set);error=errno;}
 memory_free(buf);
 if(rc==1)game_preset_set_init(set);
 errno=error;return rc;
}
int game_preset_store_save(const char *dir,const GamePresetSet *set){
 PrivateStore s;
 unsigned char *buf=memory_alloc(GAME_PRESET_SET_FILE_MAX);size_t size=0;
 if(!buf){errno=ENOMEM;return -1;}
 int rc=game_preset_set_encode(set,buf,GAME_PRESET_SET_FILE_MAX,&size),error=errno;
 if(!rc){if(store_open(&s,dir)){rc=-1;error=errno;}else{rc=private_store_write(&s,GAME_PRESET_SET_FILE,buf,size);error=errno;private_store_close(&s);}}
 memory_free(buf);errno=error;return rc;
}
static int join(char *out,size_t capacity,const char *a,const char *b){
 int n=snprintf(out,capacity,"%s/%s",a,b);if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}return 0;
}
/* "<mount>/ps5pcgamelauncher" and "<mount>/" GAME_PRESET_DIR are real directories (lstat: never a link - a drive can be
 * prepared on a PC, and a link would send an export or an import off it). create: made when missing; dir: the presets folder.
 * 0 or -1 errno (ENOENT, ELOOP, ENOTDIR). */
static int preset_dirs(const char *mount,int create,char *dir,size_t capacity){
 static const char *const levels[]={"ps5pcgamelauncher",GAME_PRESET_DIR};
 for(unsigned i=0;i<2;++i){struct stat st;
  if(join(dir,capacity,mount,levels[i]))return -1;
  if(lstat(dir,&st)){if(errno!=ENOENT||!create||(mkdir(dir,0755)&&errno!=EEXIST)||lstat(dir,&st))return -1;}
  if(S_ISLNK(st.st_mode)){errno=ELOOP;return -1;}
  if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;}
 }
 return 0;
}
static int write_all(int fd,const unsigned char *p,size_t n){
 while(n){ssize_t w=write(fd,p,n);if(w<0){if(errno==EINTR)continue;return -1;}if(!w){errno=EIO;return -1;}p+=w;n-=(size_t)w;}
 return 0;
}
int game_preset_export(const char *mount,const GamePresetExchange *x,uint32_t preset_id,char *path,size_t capacity){
 char file[64],rel[GAME_PRESET_PATH],dir[1024],full[1024],tmp[1040];
 if(path&&capacity)path[0]=0;
 if(!mount||mount[0]!='/'||!x){errno=EINVAL;return -1;}
 if(game_preset_file_name(x,preset_id,file,sizeof(file))||join(rel,sizeof(rel),GAME_PRESET_DIR,file))return -1;
 unsigned char *buf=memory_alloc(GAME_PRESET_FILE_MAX);size_t size=0;
 if(!buf){errno=ENOMEM;return -1;}
 int rc=game_preset_exchange_encode(x,buf,GAME_PRESET_FILE_MAX,&size),error=errno,fd=-1;
 if(!rc&&(preset_dirs(mount,1,dir,sizeof(dir))||join(full,sizeof(full),mount,rel)||join(tmp,sizeof(tmp),dir,".preset.tmp"))){rc=-1;error=errno;}
 if(!rc&&(fd=open(tmp,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,0644))<0){rc=-1;error=errno;}
 if(fd>=0){
  if(write_all(fd,buf,size)||fsync(fd)){rc=-1;error=errno;}
  if(close(fd)&&!rc){rc=-1;error=errno;}
  if(!rc&&rename(tmp,full)){rc=-1;error=errno;}
  if(rc)(void)unlink(tmp);
 }
 memory_free(buf);
 if(!rc&&path&&capacity)snprintf(path,capacity,"%s",rel);
 errno=error;return rc;
}
static int exchange_name(const char *name){
 size_t n=strlen(name),e=sizeof(GAME_PRESET_EXT)-1u;
 if(n<=e||n>=64||name[0]=='.')return 0;
 for(size_t i=0;i<n;++i){unsigned char c=(unsigned char)name[i];if(c<0x20||c==0x7f||c=='/'||c=='\\'||c==':')return 0;}
 for(size_t i=0;i<e;++i){char c=name[n-e+i];if((c>='A'&&c<='Z'?c|32:c)!=GAME_PRESET_EXT[i])return 0;}
 return 1;
}
static int relative_ok(const char *path){
 size_t n=strnlen(path,GAME_PRESET_PATH);
 if(!n||n>=GAME_PRESET_PATH||path[0]=='/'||strstr(path,".."))return 0;
 const char *leaf=strrchr(path,'/');
 if(leaf&&((size_t)(leaf-path)!=sizeof(GAME_PRESET_DIR)-1u||strncmp(path,GAME_PRESET_DIR,sizeof(GAME_PRESET_DIR)-1u)))return 0;
 return exchange_name(leaf?leaf+1:path);
}
int game_preset_import_read(const char *mount,const char *path,GamePresetExchange *x){
 char full[1024];struct stat st;
 if(!mount||mount[0]!='/'||!path||!x||!relative_ok(path)){errno=EINVAL;return -1;}
 if(join(full,sizeof(full),mount,path))return -1;
 if(strchr(path,'/')){char dir[1024];if(preset_dirs(mount,0,dir,sizeof(dir)))return -1;}   /* never through a linked folder */
 int fd=open(full,O_RDONLY|O_NOFOLLOW);
 if(fd<0)return -1;
 if(fstat(fd,&st)){int error=errno;close(fd);errno=error;return -1;}
 if(!S_ISREG(st.st_mode)||st.st_size<28||st.st_size>(off_t)GAME_PRESET_FILE_MAX){close(fd);errno=EINVAL;return -1;}
 size_t size=(size_t)st.st_size,at=0;unsigned char *buf=memory_alloc(size);
 if(!buf){close(fd);errno=ENOMEM;return -1;}
 while(at<size){ssize_t r=read(fd,buf+at,size-at);if(r<0&&errno==EINTR)continue;if(r<=0)break;at+=(size_t)r;}
 close(fd);
 int rc=at==size?game_preset_exchange_decode(buf,size,x):(errno=EIO,-1),error=errno;
 memory_free(buf);errno=error;return rc;
}
static void scan_dir(const char *mount,uint32_t target,const char *sub,GamePresetFileInfo *out,unsigned capacity,unsigned *count){
 char dir[1024];DIR *d;struct dirent *e;
 if(sub?(strcmp(sub,GAME_PRESET_DIR)?join(dir,sizeof(dir),mount,sub):preset_dirs(mount,0,dir,sizeof(dir))):snprintf(dir,sizeof(dir),"%s",mount)<0)return;
 if(!(d=opendir(dir)))return;
 GamePresetExchange *x=memory_alloc(sizeof(*x));
 for(unsigned seen=0;x&&*count<capacity&&seen<4096&&(e=readdir(d));++seen){
  char rel[GAME_PRESET_PATH];
  if(!exchange_name(e->d_name))continue;
  if(sub?join(rel,sizeof(rel),sub,e->d_name):snprintf(rel,sizeof(rel),"%s",e->d_name)>=(int)sizeof(rel))continue;
  if(game_preset_import_read(mount,rel,x))continue;
  unsigned at=*count;
  /* sorted by path within this mount (entries of earlier mounts stay first) */
  while(at&&out[at-1].target==target&&strcmp(out[at-1].path,rel)>0){out[at]=out[at-1];--at;}
  GamePresetFileInfo *f=&out[at];memset(f,0,sizeof(*f));snprintf(f->path,sizeof(f->path),"%s",rel);memcpy(f->name,x->name,sizeof(f->name));
  f->game=x->game;f->target=target;f->kind=x->kind;++*count;
 }
 if(x){memset(x,0,sizeof(*x));memory_free(x);}
 closedir(d);
}
unsigned game_preset_scan(const char *const *mounts,const uint32_t *targets,unsigned mount_count,GamePresetFileInfo *out,unsigned capacity){
 unsigned count=0;
 for(unsigned i=0;mounts&&targets&&out&&i<mount_count;++i){
  if(!mounts[i]||mounts[i][0]!='/')continue;
  scan_dir(mounts[i],targets[i],GAME_PRESET_DIR,out,capacity,&count);
  scan_dir(mounts[i],targets[i],NULL,out,capacity,&count);
 }
 return count;
}

/* ---------- commands ---------- */
static const char *mount_of(const GamePresetEnv *env,uint32_t target){
 for(unsigned i=0;i<env->mount_count&&i<GAME_PRESET_MOUNTS;++i)if(env->targets[i]==target&&env->mounts[i]&&env->mounts[i][0]=='/')return env->mounts[i];
 return NULL;
}
/* settings of preset into the stored profile of game (load -> apply -> the editor's merge). absent_skip: no stored profile
 * = 1 (nothing written). own: the game's settings now (the editor's copy) when game is the command's own game - its sidecar
 * values no record carries (1.4.3 review: "Synchronizacja z chmurą: Włączona", the frame limit) stay its own, saved or not.
 * 0 written, 1 skipped, -1 errno. */
static int write_game(const GamePresetEnv *env,uint32_t game,const GameProfile *settings,int absent_skip,const GamePresetExchange *game_file,
                      const GameProfile *own){
 GameProfile *p=memory_alloc(sizeof(*p));
 if(!p){errno=ENOMEM;return -1;}
 int rc=env->profile_load(env->context,game,p),error=errno;
 if(rc==1&&absent_skip){memory_free(p);return 1;}
 if(rc>=0){
  game_preset_apply(p,settings);
  if(game_file&&game_file->game==game)game_preset_apply_game(p,&game_file->settings);
  if(own&&own->appid==game){p->cloud_on=own->cloud_on&&!p->cloud_off;p->fps_limit=own->fps_limit;p->sud=own->sud;p->cpu_cores=own->cpu_cores;
   p->pad_switch=own->pad_switch;p->windows_language=own->windows_language;
   if(p->refresh!=GAME_REFRESH_120)p->refresh=own->refresh==GAME_REFRESH_OFF?GAME_REFRESH_OFF:GAME_REFRESH_DEFAULT;}   /* 1.4.4: sidecar too */
  rc=env->profile_save(env->context,p);error=errno;
 }
 memset(p,0,sizeof(*p));memory_free(p);
 errno=error;return rc<0?-1:0;
}
/* The game's settings now: the editor's copy, else the stored profile. */
static int current_profile(const GamePresetEnv *env,const GamePresetCommand *cmd,GameProfile *out){
 if(cmd->profile){if(cmd->profile->appid!=cmd->game){errno=EINVAL;return -1;}*out=*cmd->profile;return 0;}
 return env->profile_load(env->context,cmd->game,out)<0?-1:0;
}
int game_preset_run(const GamePresetEnv *env,const GamePresetCommand *cmd,GamePresetSet *set,GamePresetResult *r){
 GamePresetResult local;
 if(!r)r=&local;
 memset(r,0,sizeof(*r));
 if(!env||!cmd||!set||!env->profile_load||!env->profile_save||cmd->command<GAME_PRESET_CMD_LIST||cmd->command>=GAME_PRESET_CMD_COUNT){r->rc=-1;r->error=EINVAL;errno=EINVAL;return -1;}
 int rc=0,error=0,dirty=0;GameProfile *work=NULL;GamePresetExchange *x=NULL;
 if(game_preset_store_load(env->store_dir,set)<0){rc=-1;error=errno;goto done;}
 int needs_game=cmd->command!=GAME_PRESET_CMD_LIST&&cmd->command!=GAME_PRESET_CMD_SCAN&&cmd->command!=GAME_PRESET_CMD_RENAME&&
                cmd->command!=GAME_PRESET_CMD_DELETE&&cmd->command!=GAME_PRESET_CMD_EXPORT_PRESET;
 if(needs_game&&!game_id_valid(cmd->game)){rc=-1;error=EINVAL;goto done;}
 int at=game_preset_index(set,cmd->preset);
 switch(cmd->command){
 case GAME_PRESET_CMD_LIST:break;
 case GAME_PRESET_CMD_SAVE:{   /* new preset from this game; the game uses it from now on */
  uint32_t id=0;
  if(!(work=memory_alloc(sizeof(*work)))){rc=-1;error=ENOMEM;break;}
  if(current_profile(env,cmd,work)||game_preset_add(set,cmd->name,work,&id)||game_preset_link(set,cmd->game,id)){rc=-1;error=errno;break;}
  r->preset=id;dirty=1;
  /* the stored profile gets the settings now (a never-saved editor copy would leave the game without a record) */
  int w=write_game(env,cmd->game,&set->presets[game_preset_index(set,id)].settings,0,NULL,work);
  if(w<0)++r->followers_failed;else{++r->followers;r->game_changed=1;}
  break;
 }
 case GAME_PRESET_CMD_APPLY:{
  if(at<0){rc=-1;error=ENOENT;break;}
  if(write_game(env,cmd->game,&set->presets[at].settings,0,NULL,NULL)){rc=-1;error=errno;break;}
  r->game_changed=1;r->followers=1;
  if(game_preset_link(set,cmd->game,cmd->preset)){rc=-1;error=errno;break;}
  dirty=1;break;
 }
 case GAME_PRESET_CMD_UNLINK:if(game_preset_linked(set,cmd->game)){(void)game_preset_link(set,cmd->game,0);dirty=1;}break;
 case GAME_PRESET_CMD_UPDATE:{   /* the preset takes this game's settings; every linked game follows */
  if(at<0){rc=-1;error=ENOENT;break;}
  if(!(work=memory_alloc(sizeof(*work)))){rc=-1;error=ENOMEM;break;}
  if(current_profile(env,cmd,work)||game_preset_update(set,cmd->preset,work)||game_preset_link(set,cmd->game,cmd->preset)){rc=-1;error=errno;break;}
  if(game_preset_store_save(env->store_dir,set)){rc=-1;error=errno;break;}
  unsigned total=game_preset_followers(set,cmd->preset,NULL,0);
  uint32_t *games=memory_alloc(sizeof(uint32_t)*(total?total:1u));
  if(!games){rc=-1;error=ENOMEM;break;}
  total=game_preset_followers(set,cmd->preset,games,total);
  for(unsigned i=0;i<total;++i){
   int w=write_game(env,games[i],&set->presets[at].settings,games[i]!=cmd->game,NULL,work);
   if(w==1){(void)game_preset_link(set,games[i],0);dirty=1;continue;}   /* the game's profile is gone (removed with its data) */
   if(w<0)++r->followers_failed;else{++r->followers;if(games[i]==cmd->game)r->game_changed=1;}
  }
  memory_free(games);
  diag_emit(DIAG_PROFILE_STAGE,STAGE_FOLLOWERS,(int)r->followers);
  break;
 }
 case GAME_PRESET_CMD_RENAME:if(game_preset_rename(set,cmd->preset,cmd->name)){rc=-1;error=errno;}else dirty=1;break;
 case GAME_PRESET_CMD_DELETE:if(game_preset_delete(set,cmd->preset)){rc=-1;error=errno;}else dirty=1;break;   /* followers keep their settings */
 case GAME_PRESET_CMD_EXPORT_PRESET: case GAME_PRESET_CMD_EXPORT_GAME:{
  const char *mount=mount_of(env,cmd->target);
  if(!mount){rc=-1;error=ENODEV;break;}
  if(!(x=memory_calloc(1,sizeof(*x)))){rc=-1;error=ENOMEM;break;}
  if(cmd->command==GAME_PRESET_CMD_EXPORT_PRESET){
   if(at<0){rc=-1;error=ENOENT;break;}
   x->kind=GAME_PRESET_FILE_PRESET;memcpy(x->name,set->presets[at].name,sizeof(x->name));x->settings=set->presets[at].settings;
  }else{
   if(!(work=memory_alloc(sizeof(*work)))){rc=-1;error=ENOMEM;break;}
   if(current_profile(env,cmd,work)){rc=-1;error=errno;break;}
   x->kind=GAME_PRESET_FILE_GAME;x->game=cmd->game;game_preset_capture_game(&x->settings,work);
  }
  if(game_preset_export(mount,x,cmd->preset,r->path,sizeof(r->path))){rc=-1;error=errno;}
  break;
 }
 case GAME_PRESET_CMD_SCAN:r->file_count=game_preset_scan(env->mounts,env->targets,env->mount_count<GAME_PRESET_MOUNTS?env->mount_count:GAME_PRESET_MOUNTS,
                                                          r->files,GAME_PRESET_SCAN_MAX);break;
 case GAME_PRESET_CMD_IMPORT:{
  const char *mount=mount_of(env,cmd->target);
  if(!mount){rc=-1;error=ENODEV;break;}
  if(!(x=memory_calloc(1,sizeof(*x)))){rc=-1;error=ENOMEM;break;}
  if(game_preset_import_read(mount,cmd->path,x)){rc=-1;error=errno;break;}
  r->import_kind=x->kind;
  if(x->kind==GAME_PRESET_FILE_PRESET){   /* a new preset (the name made unique); no game changes */
   char name[GAME_PRESET_NAME];uint32_t id=0;
   if(game_preset_unique_name(set,x->name,name)||game_preset_add(set,name,&x->settings,&id)){rc=-1;error=errno;break;}
   /* game_preset_add captured the covered fields again: identical (x->settings holds only them) */
   r->preset=id;dirty=1;
  }else{   /* a game's settings: into this game (launch choices only from the same game); its preset link goes */
   r->import_other=x->game!=cmd->game;
   if(write_game(env,cmd->game,&x->settings,0,x,NULL)){rc=-1;error=errno;break;}
   r->game_changed=1;
   if(game_preset_linked(set,cmd->game)){(void)game_preset_link(set,cmd->game,0);dirty=1;}
  }
  break;
 }
 default:rc=-1;error=EINVAL;break;
 }
 if(dirty&&game_preset_store_save(env->store_dir,set)&&!rc){rc=-1;error=errno;}
done:
 if(work){memset(work,0,sizeof(*work));memory_free(work);}
 if(x){memset(x,0,sizeof(*x));memory_free(x);}
 if(rc<0&&dirty)(void)game_preset_store_load(env->store_dir,set);   /* the caller sees the set as stored */
 r->rc=rc;r->error=rc?error:0;
 diag_emit(DIAG_PROFILE_STAGE,STAGE_COMMAND+cmd->command,rc?error:0);
 errno=error;return rc;
}
int game_preset_saved(const char *store_dir,const GameProfile *profile,GamePresetSet *scratch){
 if(!store_dir||!profile){errno=EINVAL;return -1;}
 GamePresetSet *set=scratch?scratch:memory_alloc(sizeof(*set));
 if(!set){errno=ENOMEM;return -1;}
 int rc=game_preset_store_load(store_dir,set),error=errno,out=0;
 if(rc==0){
  uint32_t id=game_preset_linked(set,profile->appid);int at=game_preset_index(set,id);
  if(id&&(at<0||!game_preset_same(&set->presets[at].settings,profile))){
   (void)game_preset_link(set,profile->appid,0);
   if(game_preset_store_save(store_dir,set)){out=-1;error=errno;}else{out=1;diag_emit(DIAG_PROFILE_STAGE,STAGE_UNLINKED,0);}
  }
 }else if(rc<0)out=-1;
 if(!scratch)memory_free(set);
 errno=error;return out;
}
