/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/game_preset.c ("Moje presety", night 2026-11-15 L3; tests/test_game_preset.py, ASan/UBSan).
 * argv: scenario, work directory. The game profiles live in a fake store (the editor's merge is tested in game_launch);
 * presets.bin and the exchange files are real files under the work directory. Prints one JSON line:
 * {"ok":true|false,"failed":"<check>","line":N,...,"managed_end":bytes}. */
#include "diagnostics.h"
#include "game_id.h"
#include "game_preset.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static const char *failed;static int failed_line;
#define CHECK(c) do{if(!(c)&&!failed){failed=#c;failed_line=__LINE__;}}while(0)

/* ---- fake profile store ---- */
#define GAMES 8
static GameProfile store[GAMES];static int present[GAMES];static unsigned saves,loads;static int fail_save_game;
static int slot(uint32_t game){for(int i=0;i<GAMES;++i)if(present[i]&&store[i].appid==game)return i;return -1;}
static int fake_load(void *ctx,uint32_t game,GameProfile *out){
 (void)ctx;++loads;int i=slot(game);
 if(i<0){game_profile_init(out,game);return 1;}
 *out=store[i];return 0;
}
static int fake_save(void *ctx,const GameProfile *p){
 (void)ctx;++saves;
 if(game_profile_validate(p))return -1;
 if((int)p->appid==fail_save_game){errno=EIO;return -1;}
 int i=slot(p->appid);
 for(int k=0;i<0&&k<GAMES;++k)if(!present[k])i=k;
 if(i<0){errno=ENOSPC;return -1;}
 store[i]=*p;present[i]=1;return 0;
}
static void put_game(uint32_t game,uint32_t imports){
 GameProfile p;game_profile_init(&p,game);
 snprintf(p.executable,sizeof(p.executable),"bin/game%u.exe",(unsigned)(game&0xff));p.arch=64;
 p.detected_valid=1;memcpy(p.detected.executable,p.executable,sizeof(p.executable));p.detected.arch=64;
 p.detected.graphics=GAME_GRAPHICS_DXVK;p.detected.import_flags=imports;game_profile_reset_overrides(&p,0);
 (void)fake_save(NULL,&p);
}
/* A player's settings: custom controls, OpenGL, runtime options, a variable, language, pad extras. */
static void customise(GameProfile *p,unsigned variant){
 p->overrides|=GAME_OVERRIDE_INPUT|GAME_OVERRIDE_GRAPHICS;
 (void)game_profile_apply_preset(p,GAME_PRESET_WASD_MOUSE);p->preset=GAME_PRESET_CUSTOM;p->buttons[GAME_BUTTON_CROSS]=(uint16_t)('J'+variant);
 p->mouse_speed=(uint16_t)(900+variant);p->deadzone=10;p->rumble=40;p->graphics=GAME_GRAPHICS_OPENGL;p->ddraw=GAME_DDRAW_WINE;
 p->runtime.desktop_width=1280;p->runtime.desktop_height=720;p->runtime.scaling=GAME_SCALING_INTEGER;p->runtime.fast_clock=1;
 p->runtime.env_count=1;snprintf(p->runtime.env[0],sizeof(p->runtime.env[0]),"DXVK_FRAME_RATE=%u",variant);
 p->steam_mode=GAME_STEAM_API;p->wine_debug=GAME_WINE_DEBUG_BASIC;snprintf(p->wine_channels,sizeof(p->wine_channels),"+seh");p->language=3;
 p->light_bar=GAME_LIGHT_RED;p->trigger_resistance=20;p->cloud_off=1;
 /* runtime .19 settings (record version 12): they travel with a preset too */
 p->players=2;p->audio=GAME_AUDIO_71;p->refresh=GAME_REFRESH_120;p->overlay=GAME_OVERLAY_OFF;p->guard=GAME_GUARD_OFF;p->no_frame=GAME_NO_FRAME_600;
 p->children=GAME_CHILDREN_ON;p->dxvk=GAME_DXVK_3;   /* runtime .23 (record versions 13, 14) */
}
static GamePresetEnv env_for(const char *work,const char *dir,char mounts[2][512]){
 GamePresetEnv e;memset(&e,0,sizeof(e));e.profile_load=fake_load;e.profile_save=fake_save;e.store_dir=dir;
 snprintf(mounts[0],512,"%s/data",work);snprintf(mounts[1],512,"%s/usb0",work);mkdir(mounts[0],0755);mkdir(mounts[1],0755);
 e.mount_count=2;e.mounts[0]=mounts[0];e.mounts[1]=mounts[1];e.targets[0]=1;e.targets[1]=16;
 return e;
}
static GamePresetCommand cmd(int command,uint32_t game,uint32_t preset){GamePresetCommand c;memset(&c,0,sizeof(c));c.command=command;c.game=game;c.preset=preset;return c;}

static void scenario_settings(void){
 GameProfile *a=calloc(1,sizeof(*a)),*b=calloc(1,sizeof(*b)),*s=calloc(1,sizeof(*s));
 put_game(11,PE_IMPORT_D3D11|PE_IMPORT_XINPUT);put_game(12,PE_IMPORT_DDRAW);
 *a=store[slot(11)];customise(a,0);CHECK(!game_profile_validate(a));
 game_preset_capture(s,a);
 CHECK(s->appid==GAME_PRESET_RECORD_ID&&!s->executable[0]&&!s->detected_valid&&!game_profile_validate(s));
 CHECK(s->overrides==(GAME_OVERRIDE_INPUT|GAME_OVERRIDE_GRAPHICS)&&s->buttons[GAME_BUTTON_CROSS]=='J'&&s->graphics==GAME_GRAPHICS_OPENGL);
 CHECK(game_preset_same(s,a));
 *b=store[slot(12)];
 CHECK(!game_preset_same(s,b));
 char exe[GAME_PROFILE_PATH];memcpy(exe,b->executable,sizeof(exe));
 game_preset_apply(b,s);
 CHECK(game_preset_same(s,b)&&!strcmp(b->executable,exe)&&b->appid==12&&!strcmp(b->runtime.env[0],"DXVK_FRAME_RATE=0")&&b->language==3&&b->cloud_off==1);
 CHECK(b->players==2&&b->audio==GAME_AUDIO_71&&b->refresh==GAME_REFRESH_120&&b->overlay==GAME_OVERLAY_OFF&&b->guard==GAME_GUARD_OFF&&b->no_frame==GAME_NO_FRAME_600);
 b->players=3;CHECK(!game_preset_same(s,b));b->players=2;b->no_frame=0;CHECK(!game_preset_same(s,b));game_preset_apply(b,s);
 CHECK(b->children==GAME_CHILDREN_ON);b->children=0;CHECK(!game_preset_same(s,b));game_preset_apply(b,s);
 CHECK(b->dxvk==GAME_DXVK_3);b->dxvk=0;CHECK(!game_preset_same(s,b));game_preset_apply(b,s);
 CHECK(!game_profile_validate(b));
 /* 1.4.4 "Wyjście 120 Hz": a preset carries Włączone (the record's 1); the game's own Wyłączone (sidecar, never in a record) is
  * captured as Domyślne, compares equal to it and survives a preset without 120 Hz; a preset with 120 Hz replaces it */
 {GameProfile *o=calloc(1,sizeof(*o)),*q=calloc(1,sizeof(*q));*o=*b;o->refresh=GAME_REFRESH_OFF;CHECK(!game_profile_validate(o));
  o->pad_switch=1;
  game_preset_capture(q,o);CHECK(!q->pad_switch&&q->refresh==GAME_REFRESH_DEFAULT&&game_preset_same(q,o)&&!game_profile_validate(q));
  game_preset_apply(o,q);CHECK(o->pad_switch&&o->refresh==GAME_REFRESH_OFF);
  o->refresh=GAME_REFRESH_120;CHECK(!game_preset_same(q,o));game_preset_apply(o,q);CHECK(o->refresh==GAME_REFRESH_DEFAULT);
  o->refresh=GAME_REFRESH_OFF;CHECK(s->refresh==GAME_REFRESH_120&&!game_preset_same(s,o));game_preset_apply(o,s);CHECK(o->refresh==GAME_REFRESH_120);
  free(o);free(q);}
 /* settings without the player's controls/graphics: the game's own defaults come back (DirectDraw game: keyboard) */
 GameProfile *plain=calloc(1,sizeof(*plain));game_profile_init(plain,GAME_PRESET_RECORD_ID);
 game_preset_apply(b,plain);
 CHECK(!(b->overrides&(GAME_OVERRIDE_INPUT|GAME_OVERRIDE_GRAPHICS))&&b->preset==GAME_PRESET_ARROWS&&b->graphics==GAME_GRAPHICS_DXVK);
 CHECK(game_preset_same(plain,b)&&b->runtime.env_count==0&&!b->wine_channels[0]);
 /* a covered change is seen, a launch choice is not */
 game_preset_apply(b,s);b->runtime.fast_clock=0;CHECK(!game_preset_same(s,b));
 game_preset_apply(b,s);snprintf(b->arguments,sizeof(b->arguments),"-windowed");CHECK(game_preset_same(s,b));
 /* game exchange: launch choices with their override bits */
 GameProfile *g=calloc(1,sizeof(*g));*a=store[slot(11)];(void)game_profile_set_executable(a,"bin/other.exe",32);(void)game_profile_set_arguments(a,"-x");
 game_preset_capture_game(g,a);CHECK((g->overrides&GAME_OVERRIDE_EXECUTABLE)&&!strcmp(g->executable,"bin/other.exe")&&!strcmp(g->arguments,"-x")&&g->arch==32);
 *b=store[slot(12)];game_preset_apply_game(b,g);CHECK(!strcmp(b->executable,"bin/other.exe")&&!strcmp(b->arguments,"-x")&&(b->overrides&GAME_OVERRIDE_ARGUMENTS));
 free(a);free(b);free(s);free(plain);free(g);
}
static void scenario_names(void){
 char out[GAME_PRESET_NAME];
 CHECK(!game_preset_name_clean("  Moje sterowanie  ",out)&&!strcmp(out,"Moje sterowanie"));
 CHECK(!game_preset_name_clean("Zażółć gęślą jaźń",out));
 CHECK(game_preset_name_clean("   ",out)<0&&errno==EINVAL);
 CHECK(game_preset_name_clean("a\tb",out)<0);
 CHECK(game_preset_name_clean("\xc3\x28",out)<0);                     /* broken UTF-8 */
 CHECK(game_preset_name_clean("\xc2\x85x",out)<0);                     /* C1 control */
 char long_name[64];memset(long_name,'x',47);long_name[47]=0;CHECK(!game_preset_name_clean(long_name,out));
 long_name[47]='x';long_name[48]=0;CHECK(game_preset_name_clean(long_name,out)<0);
 GamePresetSet *set=memory_calloc(1,sizeof(*set));GameProfile p;game_profile_init(&p,11);
 game_preset_set_init(set);uint32_t a=0,b=0;
 CHECK(!game_preset_add(set,"Pad",&p,&a)&&a==1);
 CHECK(game_preset_add(set,"pad",&p,&b)<0&&errno==EEXIST);
 CHECK(!game_preset_unique_name(set,"PAD",out)&&!strcmp(out,"PAD (2)"));
 CHECK(!game_preset_add(set,out,&p,&b)&&b==2);
 CHECK(!game_preset_unique_name(set,"Pad",out)&&!strcmp(out,"Pad (3)"));
 memset(long_name,'y',47);long_name[47]=0;CHECK(!game_preset_add(set,long_name,&p,NULL));
 CHECK(!game_preset_unique_name(set,long_name,out)&&strlen(out)==47&&!strcmp(out+44,"(2)"));
 CHECK(game_preset_rename(set,b,"pad")<0&&errno==EEXIST);
 CHECK(!game_preset_rename(set,b,"Klawiatura")&&!strcmp(set->presets[game_preset_index(set,b)].name,"Klawiatura"));
 CHECK(!game_preset_rename(set,a,"PAD"));   /* its own name in another case */
 CHECK(game_preset_rename(set,99,"x")<0&&errno==ENOENT);
 memory_free(set);
}
static void scenario_codec(void){
 GamePresetSet *set=memory_calloc(1,sizeof(*set)),*back=memory_calloc(1,sizeof(*back));
 unsigned char *buf=memory_alloc(GAME_PRESET_SET_FILE_MAX);size_t size=0;
 GameProfile p;game_profile_init(&p,11);customise(&p,1);
 game_preset_set_init(set);
 for(unsigned i=0;i<GAME_PRESET_MAX;++i){char n[16];snprintf(n,sizeof(n),"Preset %u",i);CHECK(!game_preset_add(set,n,&p,NULL));}
 CHECK(game_preset_add(set,"one more",&p,NULL)<0&&errno==ENOSPC);
 for(unsigned i=0;i<GAME_PRESET_LINKS;++i)CHECK(!game_preset_link(set,GAME_ID(PROVIDER_STEAM,1000u+(i*7919u)%100000u+1u),1u+i%GAME_PRESET_MAX));
 CHECK(set->link_count==GAME_PRESET_LINKS);
 CHECK(game_preset_link(set,GAME_ID(PROVIDER_EPIC,5),1)<0&&errno==ENOSPC);
 CHECK(!game_preset_set_encode(set,buf,GAME_PRESET_SET_FILE_MAX,&size)&&size<=GAME_PRESET_SET_FILE_MAX);
 CHECK(!game_preset_set_decode(buf,size,back)&&back->count==GAME_PRESET_MAX&&back->link_count==GAME_PRESET_LINKS);
 CHECK(game_preset_same(&back->presets[5].settings,&p)&&!strcmp(back->presets[31].name,"Preset 31"));
 for(unsigned i=1;i<back->link_count;++i)CHECK(back->links[i].game>back->links[i-1].game);
 buf[size/2]^=1;CHECK(game_preset_set_decode(buf,size,back)<0&&errno==EINVAL&&back->count==0);buf[size/2]^=1;
 CHECK(game_preset_set_decode(buf,size-1,back)<0);
 buf[8]=2;CHECK(game_preset_set_decode(buf,size,back)<0&&errno==ENOTSUP);buf[8]=1;
 CHECK(!game_preset_set_decode(buf,size,back));
 /* delete drops the preset's links; unlink one game */
 unsigned before=game_preset_followers(back,1,NULL,0);
 CHECK(before>0&&!game_preset_delete(back,1)&&game_preset_followers(back,1,NULL,0)==0&&back->link_count==GAME_PRESET_LINKS-before);
 uint32_t g=back->links[0].game;CHECK(!game_preset_link(back,g,0)&&!game_preset_linked(back,g));
 CHECK(game_preset_link(back,g,1)<0&&errno==ENOENT);
 CHECK(game_preset_link(back,0,2)<0&&errno==EINVAL);
 /* exchange file codec */
 GamePresetExchange *x=memory_calloc(1,sizeof(*x)),*y=memory_calloc(1,sizeof(*y));
 x->kind=GAME_PRESET_FILE_PRESET;snprintf(x->name,sizeof(x->name),"Mój pad!");game_preset_capture(&x->settings,&p);
 CHECK(!game_preset_exchange_encode(x,buf,GAME_PRESET_FILE_MAX,&size)&&!game_preset_exchange_decode(buf,size,y)&&!strcmp(y->name,"Mój pad!")&&y->kind==1);
 char name[64];CHECK(!game_preset_file_name(x,7,name,sizeof(name))&&!strcmp(name,"preset-m-j-pad.ps5pcgl"));
 snprintf(x->name,sizeof(x->name),"ąę");CHECK(!game_preset_file_name(x,7,name,sizeof(name))&&!strcmp(name,"preset-7.ps5pcgl"));
 buf[30]^=0x40;CHECK(game_preset_exchange_decode(buf,size,y)<0);buf[30]^=0x40;
 buf[20]=9;CHECK(game_preset_exchange_decode(buf,size,y)<0);buf[20]=1;
 x->kind=GAME_PRESET_FILE_GAME;x->name[0]=0;x->game=GAME_ID(PROVIDER_EPIC,3);
 CHECK(!game_preset_file_name(x,0,name,sizeof(name))&&!strcmp(name,"game-epic-3.ps5pcgl"));
 x->game=0;CHECK(game_preset_exchange_encode(x,buf,GAME_PRESET_FILE_MAX,&size)<0);
 memory_free(x);memory_free(y);memory_free(buf);memory_free(set);memory_free(back);
}
static void scenario_flow(const char *work){
 char dir[512],mounts[2][512];snprintf(dir,sizeof(dir),"%s/presets",work);
 GamePresetEnv e=env_for(work,dir,mounts);
 GamePresetSet *set=memory_calloc(1,sizeof(*set));GamePresetResult *r=memory_calloc(1,sizeof(*r));
 GameProfile *edit=memory_calloc(1,sizeof(*edit));
 uint32_t A=GAME_ID(PROVIDER_STEAM,220),B=GAME_ID(PROVIDER_EPIC,7),C=GAME_ID(PROVIDER_GOG,9);
 put_game(A,PE_IMPORT_D3D9);put_game(B,PE_IMPORT_DDRAW);put_game(C,PE_IMPORT_D3D11);
 GamePresetCommand c=cmd(GAME_PRESET_CMD_LIST,0,0);
 CHECK(!game_preset_run(&e,&c,set,r)&&set->count==0);
 /* "Zapisz jako mój preset" from A's editor copy (unsaved changes count) */
 *edit=store[slot(A)];customise(edit,0);
 c=cmd(GAME_PRESET_CMD_SAVE,A,0);snprintf(c.name,sizeof(c.name),"  Klawiatura  ");c.profile=edit;
 CHECK(!game_preset_run(&e,&c,set,r)&&r->preset==1&&r->game_changed&&set->count==1&&!strcmp(set->presets[0].name,"Klawiatura"));
 CHECK(game_preset_linked(set,A)==1&&game_preset_same(&set->presets[0].settings,&store[slot(A)]));
 uint32_t id=r->preset;
 c=cmd(GAME_PRESET_CMD_SAVE,A,0);snprintf(c.name,sizeof(c.name),"KLAWIATURA");c.profile=edit;
 CHECK(game_preset_run(&e,&c,set,r)<0&&r->error==EEXIST&&set->count==1);
 /* "Użyj dla tej gry" on B: its launch choices stay */
 char exe[GAME_PROFILE_PATH];memcpy(exe,store[slot(B)].executable,sizeof(exe));
 c=cmd(GAME_PRESET_CMD_APPLY,B,id);
 CHECK(!game_preset_run(&e,&c,set,r)&&r->game_changed&&game_preset_linked(set,B)==id);
 CHECK(game_preset_same(&set->presets[0].settings,&store[slot(B)])&&!strcmp(store[slot(B)].executable,exe)&&store[slot(B)].appid==B);
 /* "Zaktualizuj z ustawień tej gry" from A: B follows */
 customise(edit,5);edit->runtime.fast_clock=0;
 c=cmd(GAME_PRESET_CMD_UPDATE,A,id);c.profile=edit;
 CHECK(!game_preset_run(&e,&c,set,r)&&r->followers==2&&!r->followers_failed&&r->game_changed);
 CHECK(store[slot(B)].buttons[GAME_BUTTON_CROSS]=='J'+5&&!store[slot(B)].runtime.fast_clock&&!strcmp(store[slot(B)].runtime.env[0],"DXVK_FRAME_RATE=5"));
 /* the player changes a covered setting of B in its editor: B leaves the preset; A's own save keeps A linked */
 store[slot(B)].rumble=77;CHECK(game_preset_saved(dir,&store[slot(B)],NULL)==1);
 CHECK(game_preset_saved(dir,&store[slot(A)],set)==0);
 c=cmd(GAME_PRESET_CMD_LIST,A,0);CHECK(!game_preset_run(&e,&c,set,r)&&!game_preset_linked(set,B)&&game_preset_linked(set,A)==id);
 customise(edit,6);c=cmd(GAME_PRESET_CMD_UPDATE,A,id);c.profile=edit;
 CHECK(!game_preset_run(&e,&c,set,r)&&r->followers==1&&store[slot(B)].rumble==77&&store[slot(B)].buttons[GAME_BUTTON_CROSS]=='J'+5);
 /* a follower whose profile is gone (removed with its data) loses its link at the next update; a failed write is counted */
 c=cmd(GAME_PRESET_CMD_APPLY,C,id);CHECK(!game_preset_run(&e,&c,set,r));
 present[slot(C)]=0;
 c=cmd(GAME_PRESET_CMD_APPLY,B,id);CHECK(!game_preset_run(&e,&c,set,r));
 fail_save_game=(int)B;c=cmd(GAME_PRESET_CMD_UPDATE,A,id);c.profile=edit;
 CHECK(!game_preset_run(&e,&c,set,r)&&r->followers==1&&r->followers_failed==1&&!game_preset_linked(set,C)&&game_preset_linked(set,B)==id);
 fail_save_game=0;CHECK(slot(C)<0);
 c=cmd(GAME_PRESET_CMD_APPLY,B,99);CHECK(game_preset_run(&e,&c,set,r)<0&&r->error==ENOENT);
 /* rename, unlink, delete: followers keep their settings */
 c=cmd(GAME_PRESET_CMD_RENAME,0,id);snprintf(c.name,sizeof(c.name),"Pad");CHECK(!game_preset_run(&e,&c,set,r)&&!strcmp(set->presets[0].name,"Pad"));
 c=cmd(GAME_PRESET_CMD_UNLINK,A,0);CHECK(!game_preset_run(&e,&c,set,r)&&!game_preset_linked(set,A));
 GameProfile keep=store[slot(B)];
 c=cmd(GAME_PRESET_CMD_DELETE,0,id);CHECK(!game_preset_run(&e,&c,set,r)&&set->count==0&&set->link_count==0);
 CHECK(!memcmp(&keep,&store[slot(B)],sizeof(keep)));
 /* stored set survives a reload; a damaged presets.bin is refused, never replaced */
 c=cmd(GAME_PRESET_CMD_SAVE,A,0);snprintf(c.name,sizeof(c.name),"Nowy");c.profile=NULL;CHECK(!game_preset_run(&e,&c,set,r)&&r->preset==2);
 char file[600];snprintf(file,sizeof(file),"%s/" GAME_PRESET_SET_FILE,dir);
 FILE *f=fopen(file,"r+b");CHECK(f!=NULL);if(f){fseek(f,40,SEEK_SET);fputc(0x5a,f);fclose(f);}
 c=cmd(GAME_PRESET_CMD_SAVE,A,0);snprintf(c.name,sizeof(c.name),"Inny");
 CHECK(game_preset_run(&e,&c,set,r)<0&&r->error==EINVAL);
 c=cmd(GAME_PRESET_CMD_SAVE,0,0);CHECK(game_preset_run(&e,&c,set,r)<0);
 /* 1.4.3 review: "Zapisz jako mój preset" / "Zaktualizuj z ustawień tej gry" keep this game's full cloud mode - also an unsaved
  * Włączona of the editor (the sidecar's cloud_on, which no preset record carries) - and its frame limit; another game keeps its
  * own Włączona under a preset that is not Off, an Off preset turns it off */
 {char dir2[512];snprintf(dir2,sizeof(dir2),"%s/presets2",work);e.store_dir=dir2;
  *edit=store[slot(A)];edit->cloud_off=0;edit->cloud_on=1;edit->fps_limit=GAME_FPS_LIMIT_60;   /* unsaved */
  edit->windows_language=8;edit->pad_switch=1;
  CHECK(!store[slot(A)].pad_switch&&!store[slot(A)].cloud_on&&store[slot(A)].fps_limit!=GAME_FPS_LIMIT_60);
  c=cmd(GAME_PRESET_CMD_SAVE,A,0);snprintf(c.name,sizeof(c.name),"Chmura");c.profile=edit;
  CHECK(!game_preset_run(&e,&c,set,r)&&store[slot(A)].cloud_on==1&&!store[slot(A)].cloud_off&&store[slot(A)].fps_limit==GAME_FPS_LIMIT_60);
  uint32_t cid=r->preset;
  store[slot(B)].cloud_off=0;store[slot(B)].cloud_on=1;
  c=cmd(GAME_PRESET_CMD_APPLY,B,cid);CHECK(!game_preset_run(&e,&c,set,r)&&store[slot(B)].cloud_on==1&&!store[slot(B)].cloud_off);
  CHECK(store[slot(A)].windows_language==8&&!store[slot(B)].windows_language);
  CHECK(store[slot(A)].pad_switch&&!store[slot(B)].pad_switch);
  edit->pad_switch=0;store[slot(B)].pad_switch=1;
  edit->cloud_on=0;edit->cloud_off=1;c=cmd(GAME_PRESET_CMD_UPDATE,A,cid);c.profile=edit;
  CHECK(!game_preset_run(&e,&c,set,r)&&store[slot(A)].cloud_off&&!store[slot(A)].cloud_on&&store[slot(B)].cloud_off&&!store[slot(B)].cloud_on);
  CHECK(!store[slot(A)].pad_switch&&store[slot(B)].pad_switch);
  edit->cloud_off=0;edit->cloud_on=1;c=cmd(GAME_PRESET_CMD_UPDATE,A,cid);c.profile=edit;
  CHECK(!game_preset_run(&e,&c,set,r)&&store[slot(A)].cloud_on&&!store[slot(A)].cloud_off&&!store[slot(B)].cloud_on&&!store[slot(B)].cloud_off);
  /* 1.4.4: the editor's unsaved "Wyjście 120 Hz: Wyłączone" (a sidecar value too) stays this game's; B keeps its Domyślne */
  edit->refresh=GAME_REFRESH_OFF;c=cmd(GAME_PRESET_CMD_UPDATE,A,cid);c.profile=edit;
  CHECK(!game_preset_run(&e,&c,set,r)&&store[slot(A)].refresh==GAME_REFRESH_OFF&&store[slot(B)].refresh!=GAME_REFRESH_OFF);
  edit->refresh=GAME_REFRESH_DEFAULT;c=cmd(GAME_PRESET_CMD_UPDATE,A,cid);c.profile=edit;
  CHECK(!game_preset_run(&e,&c,set,r)&&store[slot(A)].refresh==GAME_REFRESH_DEFAULT);
  e.store_dir=dir;}
 memory_free(set);memory_free(r);memory_free(edit);
}
static void scenario_files(const char *work){
 char dir[512],mounts[2][512];snprintf(dir,sizeof(dir),"%s/presets",work);
 GamePresetEnv e=env_for(work,dir,mounts);
 GamePresetSet *set=memory_calloc(1,sizeof(*set));GamePresetResult *r=memory_calloc(1,sizeof(*r));
 GameProfile *edit=memory_calloc(1,sizeof(*edit));
 uint32_t A=GAME_ID(PROVIDER_STEAM,220),B=GAME_ID(PROVIDER_STEAM,400);
 put_game(A,PE_IMPORT_D3D9);put_game(B,PE_IMPORT_D3D11);
 *edit=store[slot(A)];customise(edit,2);(void)game_profile_set_executable(edit,"bin/alt.exe",64);(void)game_profile_set_arguments(edit,"-dx9");
 GamePresetCommand c=cmd(GAME_PRESET_CMD_SAVE,A,0);snprintf(c.name,sizeof(c.name),"Moje Ustawienia");c.profile=edit;
 CHECK(!game_preset_run(&e,&c,set,r));uint32_t id=r->preset;
 c=cmd(GAME_PRESET_CMD_EXPORT_PRESET,0,id);c.target=16;
 CHECK(!game_preset_run(&e,&c,set,r)&&!strcmp(r->path,"ps5pcgamelauncher/presets/preset-moje-ustawienia.ps5pcgl"));
 char path[700];snprintf(path,sizeof(path),"%s/%s",mounts[1],r->path);struct stat st;CHECK(!stat(path,&st)&&S_ISREG(st.st_mode));
 c=cmd(GAME_PRESET_CMD_EXPORT_GAME,A,0);c.target=1;c.profile=edit;
 CHECK(!game_preset_run(&e,&c,set,r)&&!strcmp(r->path,"ps5pcgamelauncher/presets/game-steam-220.ps5pcgl"));
 c=cmd(GAME_PRESET_CMD_EXPORT_GAME,A,0);c.target=17;CHECK(game_preset_run(&e,&c,set,r)<0&&r->error==ENODEV);
 /* a copy at the root of the USB drive, a junk file and a link are listed / skipped */
 char from[700],to[700];snprintf(from,sizeof(from),"%s/ps5pcgamelauncher/presets/game-steam-220.ps5pcgl",mounts[0]);
 snprintf(to,sizeof(to),"%s/copied.PS5PCGL",mounts[1]);
 {FILE *in=fopen(from,"rb"),*out=fopen(to,"wb");char b[8192];size_t n;CHECK(in&&out);while(in&&out&&(n=fread(b,1,sizeof(b),in)))fwrite(b,1,n,out);if(in)fclose(in);if(out)fclose(out);}
 snprintf(to,sizeof(to),"%s/junk.ps5pcgl",mounts[1]);{FILE *j=fopen(to,"wb");if(j){fputs("not a preset",j);fclose(j);}}
 snprintf(to,sizeof(to),"%s/link.ps5pcgl",mounts[1]);CHECK(!symlink(from,to));
 c=cmd(GAME_PRESET_CMD_SCAN,A,0);
 CHECK(!game_preset_run(&e,&c,set,r)&&r->file_count==3);
 CHECK(r->files[0].target==1&&r->files[0].kind==GAME_PRESET_FILE_GAME&&r->files[0].game==A);
 CHECK(r->files[1].target==16&&!strcmp(r->files[1].path,"copied.PS5PCGL")&&r->files[1].kind==GAME_PRESET_FILE_GAME);
 CHECK(r->files[2].target==16&&r->files[2].kind==GAME_PRESET_FILE_PRESET&&!strcmp(r->files[2].name,"Moje Ustawienia"));
 GamePresetFileInfo files[GAME_PRESET_SCAN_MAX];memcpy(files,r->files,sizeof(files));
 /* import of the preset: a second preset with a unique name, no game changes */
 c=cmd(GAME_PRESET_CMD_IMPORT,B,0);c.target=files[2].target;snprintf(c.path,sizeof(c.path),"%s",files[2].path);
 GameProfile before=store[slot(B)];
 CHECK(!game_preset_run(&e,&c,set,r)&&r->import_kind==GAME_PRESET_FILE_PRESET&&!r->game_changed&&set->count==2);
 CHECK(!strcmp(set->presets[1].name,"Moje Ustawienia (2)")&&game_preset_same(&set->presets[1].settings,&set->presets[0].settings));
 CHECK(!memcmp(&before,&store[slot(B)],sizeof(before)));
 /* a game's settings into another game: covered settings only */
 c=cmd(GAME_PRESET_CMD_IMPORT,B,0);c.target=files[1].target;snprintf(c.path,sizeof(c.path),"%s",files[1].path);
 CHECK(!game_preset_run(&e,&c,set,r)&&r->import_kind==GAME_PRESET_FILE_GAME&&r->import_other&&r->game_changed);
 CHECK(game_preset_same(&set->presets[0].settings,&store[slot(B)])&&strcmp(store[slot(B)].executable,"bin/alt.exe"));
 /* ... and into the same game (after a reinstall): its launch choices too; the game leaves its preset */
 put_game(A,PE_IMPORT_D3D9);CHECK(game_preset_linked(set,A)==id);
 c=cmd(GAME_PRESET_CMD_IMPORT,A,0);c.target=files[0].target;snprintf(c.path,sizeof(c.path),"%s",files[0].path);
 CHECK(!game_preset_run(&e,&c,set,r)&&!r->import_other&&!strcmp(store[slot(A)].executable,"bin/alt.exe")&&!strcmp(store[slot(A)].arguments,"-dx9"));
 CHECK(!game_preset_linked(set,A));
 /* paths outside the listed places are refused */
 c=cmd(GAME_PRESET_CMD_IMPORT,A,0);c.target=16;snprintf(c.path,sizeof(c.path),"../usb0/copied.PS5PCGL");CHECK(game_preset_run(&e,&c,set,r)<0&&r->error==EINVAL);
 snprintf(c.path,sizeof(c.path),"other/dir/x.ps5pcgl");CHECK(game_preset_run(&e,&c,set,r)<0&&r->error==EINVAL);
 snprintf(c.path,sizeof(c.path),"link.ps5pcgl");CHECK(game_preset_run(&e,&c,set,r)<0);
 snprintf(c.path,sizeof(c.path),"junk.ps5pcgl");CHECK(game_preset_run(&e,&c,set,r)<0&&r->error==EINVAL);
 /* 1.4.2 review: a drive prepared with a link as its presets folder - no export through it, nothing listed or imported */
 {char presets[700],moved[700],elsewhere[700];snprintf(presets,sizeof(presets),"%s/ps5pcgamelauncher/presets",mounts[1]);
  snprintf(moved,sizeof(moved),"%s/presets-real",work);snprintf(elsewhere,sizeof(elsewhere),"%s/elsewhere",work);
  CHECK(!rename(presets,moved)&&!mkdir(elsewhere,0755));
  char inside[760];snprintf(inside,sizeof(inside),"%s/preset-moje-ustawienia.ps5pcgl",moved);char there[760];snprintf(there,sizeof(there),"%s/preset-moje-ustawienia.ps5pcgl",elsewhere);
  CHECK(!rename(inside,there)&&!symlink(elsewhere,presets));
  c=cmd(GAME_PRESET_CMD_EXPORT_GAME,A,0);c.target=16;c.profile=edit;CHECK(game_preset_run(&e,&c,set,r)<0);
  char probe[760];snprintf(probe,sizeof(probe),"%s/game-steam-220.ps5pcgl",elsewhere);struct stat ls;CHECK(lstat(probe,&ls)&&errno==ENOENT);
  c=cmd(GAME_PRESET_CMD_SCAN,A,0);CHECK(!game_preset_run(&e,&c,set,r));
  for(unsigned i=0;i<r->file_count;++i)CHECK(r->files[i].target!=16||!strchr(r->files[i].path,'/'));
  c=cmd(GAME_PRESET_CMD_IMPORT,B,0);c.target=16;snprintf(c.path,sizeof(c.path),"ps5pcgamelauncher/presets/preset-moje-ustawienia.ps5pcgl");
  CHECK(game_preset_run(&e,&c,set,r)<0);}
 memory_free(set);memory_free(r);memory_free(edit);
}
int main(int argc,char **argv){
 if(argc<3)return 2;
 const char *s=argv[1],*work=argv[2];
 if(!strcmp(s,"settings"))scenario_settings();
 else if(!strcmp(s,"names"))scenario_names();
 else if(!strcmp(s,"codec"))scenario_codec();
 else if(!strcmp(s,"flow"))scenario_flow(work);
 else if(!strcmp(s,"files"))scenario_files(work);
 else return 2;
 MemoryStats m;memory_stats(&m);
 printf("{\"ok\":%s,\"failed\":\"",failed?"false":"true");
 for(const char *c=failed?failed:"";*c;++c){if(*c=='"'||*c=='\\')putchar('\\');putchar(*c);}
 printf("\",\"line\":%d,\"managed_end\":%llu}\n",failed_line,(unsigned long long)m.current);
 return 0;
}
