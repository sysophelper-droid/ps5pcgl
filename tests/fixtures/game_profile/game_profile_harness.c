/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/game_profile.c (tests/test_game_profile.py; ASan/UBSan).
 * private_store.c is built with -Drename=gp_test_rename so an interrupted publication can be simulated. */
#include "diagnostics.h"
#include "i18n.h"
#include "game_profile.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>

static int events[64][2];static unsigned event_count;
void diag_emit(diag_event event,int result,int error){
 if(event!=DIAG_PROFILE_STAGE)abort();
 if(event_count<64){events[event_count][0]=result;events[event_count][1]=error;}++event_count;
}
int gp_test_rename(const char *from,const char *to){
 static int count;++count;
 if(getenv("GP_FAIL_RENAME")){errno=EIO;return -1;}
 /* 1.4.4 (review N5): the Nth publication of this process fails (EIO) or the process dies right before it (a crash) */
 const char *at=getenv("GP_RENAME_FAIL_AT");if(at&&atoi(at)==count){errno=EIO;return -1;}
 at=getenv("GP_RENAME_CRASH_AT");if(at&&atoi(at)==count){fflush(stdout);_exit(3);}
 return rename(from,to);
}
/* private_store.c is also built with -Dunlink=gp_test_unlink: GP_UNLINK_FAIL=<suffix> fails the removal of files ending so (EIO) */
int gp_test_unlink(const char *path){
 const char *f=getenv("GP_UNLINK_FAIL");size_t n=f?strlen(f):0,l=strlen(path);
 if(n&&l>=n&&!strcmp(path+l-n,f)){errno=EIO;return -1;}
 return unlink(path);
}
static void js(const char *s){
 putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');
}
static void print_profile(const GameProfile *p){
 char t[32];
 printf("{\"appid\":%u,\"overrides\":%u,\"executable\":",p->appid,p->overrides);js(p->executable);
 printf(",\"arguments\":");js(p->arguments);printf(",\"working_dir\":");js(p->working_dir);printf(",\"unwrapped\":");js(p->unwrapped);
 printf(",\"arch\":%u,\"graphics\":%u,\"input_mode\":%u,\"preset\":%u,\"mouse_stick\":%u,\"deadzone\":%u,\"favorite\":%u,\"compat\":%u,"
  "\"reason\":%u,\"drm\":%u,\"detected_valid\":%u,\"ddraw\":%u,\"cloud_off\":%u,\"steam_mode\":%u,\"wine_debug\":%u,\"trigger_deadzone\":%u,\"rumble\":%u,\"language\":%u,\"trigger_rumble\":%u,\"trigger_resistance\":%u,\"light_bar\":%u,\"input_switch\":%u,\"switch_preset\":%u,\"mouse_speed\":%u,\"last_played\":%llu,\"compat_note\":",
  p->arch,p->graphics,p->input_mode,p->preset,p->mouse_stick,p->deadzone,p->favorite,p->compat,p->reason,p->drm,
  p->detected_valid,p->ddraw,p->cloud_off,p->steam_mode,p->wine_debug,p->trigger_deadzone,p->rumble,p->language,p->trigger_rumble,p->trigger_resistance,p->light_bar,p->input_switch,p->switch_preset,p->mouse_speed,(unsigned long long)p->last_played);
 js(p->compat_note);
 {char en[GAME_PROFILE_NOTE];(void)game_note_builtin(I18N_LANG_EN,&p->compat_code,en,sizeof(en));
  printf(",\"compat_code\":[%u,%u,%u],\"compat_note_en\":",p->compat_code.code,p->compat_code.variant,p->compat_code.arch);js(en);}
 printf(",\"wine_channels\":");js(p->wine_channels);
 printf(",\"players\":%u,\"audio\":%u,\"refresh\":%u,\"overlay\":%u,\"guard\":%u,\"no_frame\":%u",p->players,p->audio,p->refresh,p->overlay,p->guard,p->no_frame);
 printf(",\"children\":%u,\"dxvk\":%u,\"d3dx\":%u,\"fps_limit\":%u,\"cloud_on\":%u",p->children,p->dxvk,p->d3dx,p->fps_limit,p->cloud_on);
 printf(",\"sud\":%u,\"cpu_cores\":%u",p->sud,p->cpu_cores);   /* 1.4.5: "<stem>.d.bin" */
 printf(",\"pad_switch\":%u,\"windows_language\":%u",p->pad_switch,p->windows_language);
 printf(",\"buttons\":{");
 for(int i=0;i<GAME_PROFILE_BUTTONS;++i){if(game_binding_token(p->buttons[i],t,sizeof(t)))strcpy(t,"?");printf("%s\"%s\":",i?",":"",game_button_token(i));js(t);}
 printf("},\"sticks\":{");
 for(int i=0;i<GAME_PROFILE_STICK_KEYS;++i){if(game_binding_token(p->stick_keys[i],t,sizeof(t)))strcpy(t,"?");printf("%s\"%s\":",i?",":"",game_stick_key_token(i));js(t);}
 const GameProfileDetected *d=&p->detected;
 printf("},\"detected\":{\"executable\":");js(d->executable);printf(",\"arguments\":");js(d->arguments);printf(",\"working_dir\":");js(d->working_dir);
 printf(",\"arch\":%u,\"graphics\":%u,\"drm\":%u,\"compat\":%u,\"reason\":%u,\"variant\":%u,\"confidence\":%u,\"role\":%u,\"imports\":%u,\"stub_app\":%u,\"note\":",
  d->arch,d->graphics,d->drm,d->compat,d->reason,d->steamstub_variant,d->confidence,d->role,d->import_flags,d->steamstub_app_id);
 js(d->note);printf(",\"note_code\":[%u,%u,%u]",d->note_code.code,d->note_code.variant,d->note_code.arch);
 const GameRuntimeOptions *o=&p->runtime;
 printf("},\"runtime\":{\"desktop\":[%u,%u],\"scaling\":%u,\"view\":%u,\"show_fps\":%u,\"cpu\":%u,\"threads\":%u,\"shared_input\":%u,"
  "\"fast_clock\":%u,\"env\":[",o->desktop_width,o->desktop_height,o->scaling,o->view,o->show_fps,o->cpu,o->thread_scheduling,o->shared_input,o->fast_clock);
 for(unsigned i=0;i<o->env_count&&i<GAME_PROFILE_ENV;++i){if(i)putchar(',');js(o->env[i]);}
 printf("]},\"labels\":[");js(game_input_mode_label(p->input_mode));putchar(',');js(game_compat_label(p->compat));
 putchar(',');js(game_drm_label(p->drm));putchar(',');js(game_graphics_token(p->graphics));putchar(',');js(game_preset_token(p->preset));printf("]}");
}
static void print_events(void){printf(",\"events\":[");for(unsigned i=0;i<event_count&&i<64;++i)printf("%s[%d,%d]",i?",":"",events[i][0],events[i][1]);printf("]");}
static void sample(GameProfile *p,uint32_t appid,int variant){
 game_profile_init(p,appid);
 if(variant==43||variant==44){p->windows_language=variant==43?8:GAME_WINDOWS_LANGUAGES;variant=1;}
 if(variant>=40&&variant<=42){p->pad_switch=variant==41?2:1;variant=variant==42?39:1;}   /* same record bytes as 1 or 39 */
 strcpy(p->executable,"Bin/Win64/Gra Zażółć.exe");strcpy(p->arguments,"-novid -lang=pl \"-x y\"");strcpy(p->working_dir,"Bin/Win64");
 p->arch=64;p->graphics=GAME_GRAPHICS_DXVK;(void)game_profile_apply_preset(p,variant==2?GAME_PRESET_ARROWS:GAME_PRESET_WASD_MOUSE);
 p->buttons[GAME_BUTTON_TOUCHPAD]=0x5B;p->mouse_speed=(uint16_t)(1500+variant);p->favorite=1;p->last_played=1761300000ull+(uint64_t)variant;
 p->overrides=GAME_OVERRIDE_INPUT|GAME_OVERRIDE_GRAPHICS;p->compat=GAME_COMPAT_ISSUES;p->reason=GAME_REASON_USER;strcpy(p->compat_note,"dźwięk trzeszczy");
 strcpy(p->unwrapped,"Bin/Win64/Gra.ps5steam.exe");p->drm=GAME_DRM_STEAMSTUB_UNWRAPPED;p->detected_valid=1;
 strcpy(p->detected.executable,"Bin/Win64/Gra Zażółć.exe");p->detected.arch=64;p->detected.graphics=GAME_GRAPHICS_D3D12;p->detected.drm=GAME_DRM_STEAMSTUB_UNWRAPPED;
 p->detected.steamstub_variant=STEAMSTUB_V31;p->detected.steamstub_app_id=appid;p->detected.import_flags=PE_IMPORT_D3D12|PE_IMPORT_STEAM_API64;p->detected.confidence=2;
 if(variant==3)p->ddraw=GAME_DDRAW_WINE;   /* record version 2 */
 if(variant==6||variant==7||variant==5)p->cloud_off=1;   /* record version 4: Steam Cloud off */
 if(variant==8)p->steam_mode=GAME_STEAM_CLIENT;            /* record version 5: Steam emulation chosen */
 if(variant==9)p->wine_debug=GAME_WINE_DEBUG_VERBOSE;      /* record version 6: Wine diagnostic log on */
 if(variant==10){p->deadzone=33;p->trigger_deadzone=10;p->rumble=60;}   /* record version 7: pad tuning */
 if(variant==11){p->rumble=0;}                                          /* record version 7: rumble off only */
 if(variant==12)(void)game_profile_set_language(p,4);                   /* record version 8: "Język gry" francuski */
 if(variant==13){p->trigger_rumble=40;p->trigger_resistance=25;p->light_bar=GAME_LIGHT_ORANGE;p->input_switch=1;p->switch_preset=GAME_SWITCH_PRESET_ARROWS;}
 if(variant==14)p->runtime.show_fps=GAME_FPS_EXTENDED;                  /* record version 9: the extended overlay alone */
 if(variant==15)p->switch_preset=GAME_SWITCH_PRESET_WASD;              /* record version 9: the switch is always on, its keys kept */
 if(variant==16)strcpy(p->wine_channels,"+reg,+seh");                   /* record version 10: "Własne kanały Wine" */
 if(variant==17||variant==18){   /* record version 11: runtime .6 mouse side buttons / wheel (18: with own Wine channels) */
  p->buttons[GAME_BUTTON_L1]=GAME_BIND_MOUSE_X1;p->buttons[GAME_BUTTON_R1]=GAME_BIND_MOUSE_WHEEL_DOWN;
  p->stick_keys[GAME_STICK_RIGHT_UP]=GAME_BIND_MOUSE_WHEEL_UP;if(variant==18)strcpy(p->wine_channels,"+reg,+seh");
 }
 if(variant==19){p->players=3;p->audio=GAME_AUDIO_71;p->refresh=GAME_REFRESH_120;p->overlay=GAME_OVERLAY_OFF;p->guard=GAME_GUARD_OFF;p->no_frame=GAME_NO_FRAME_600;}   /* v12 */
 if(variant==20){p->input_mode=GAME_INPUT_PLAYSTATION;p->overrides|=GAME_OVERRIDE_INPUT;}   /* record version 12: the PlayStation mode alone */
 if(variant==21){p->graphics=GAME_GRAPHICS_WINED3D;p->overrides|=GAME_OVERRIDE_GRAPHICS;}   /* record version 13: WineD3D on Vulkan alone */
 if(variant==22){p->graphics=GAME_GRAPHICS_2D;p->overrides|=GAME_OVERRIDE_GRAPHICS;p->children=GAME_CHILDREN_ON;}   /* v13: 2D + children */
 if(variant==23)p->children=GAME_CHILDREN_ON;                         /* record version 13: helper processes alone */
 if(variant==24)p->dxvk=GAME_DXVK_3;                                  /* record version 14: DXVK 3.1.1 alone (C37) */
 if(variant==25){p->dxvk=GAME_DXVK_3;p->children=GAME_CHILDREN_ON;}   /* record version 14 with the version 13 byte */
 if(variant==26)p->d3dx=GAME_D3DX_OFF;                                /* record version 15: native D3DX off alone (1.2.8) */
 if(variant==27){p->d3dx=GAME_D3DX_ON;p->dxvk=GAME_DXVK_3;}           /* record version 15 with the version 14 byte */
 if(variant==28)p->fps_limit=GAME_FPS_LIMIT_30;                       /* "Limit klatek" alone (runtime .37): the sidecar, record v1 */
 if(variant==29){p->fps_limit=GAME_FPS_LIMIT_OFF;p->d3dx=GAME_D3DX_ON;}  /* the sidecar beside a version 15 record */
 if(variant==30)p->cloud_on=1;                                        /* 1.4.3: "Synchronizacja z chmurą: Włączona" alone: the sidecar, record v1 */
 if(variant==31){p->cloud_on=1;p->fps_limit=GAME_FPS_LIMIT_60;}        /* both sidecar settings */
 if(variant==33)p->refresh=GAME_REFRESH_OFF;                          /* 1.4.4: "Wyjście 120 Hz: Wyłączone" alone: sidecar v5, record v1 */
 if(variant==34){p->refresh=GAME_REFRESH_OFF;p->cloud_on=1;p->fps_limit=GAME_FPS_LIMIT_30;}   /* every sidecar setting */
 if(variant==36){p->refresh=GAME_REFRESH_OFF;p->players=2;p->fps_limit=GAME_FPS_LIMIT_30;}   /* Wyłączone + another record (v12) */
 if(variant==37)p->sud=GAME_SUD_ON;                                    /* 1.4.5: "Denuvo: bezpośrednie wywołania" alone: "<stem>.d.bin", record v1 */
 if(variant==38)p->cpu_cores=GAME_CPU_CORES_6;                         /* "Rdzenie CPU" alone */
 if(variant==39){p->sud=GAME_SUD_ON;p->cpu_cores=GAME_CPU_CORES_8;p->refresh=GAME_REFRESH_OFF;p->fps_limit=GAME_FPS_LIMIT_30;}   /* with .y.bin and .x.bin */
 if(variant==4||variant==5||variant==7){   /* record version 3: runtime options */
  GameRuntimeOptions *o=&p->runtime;o->desktop_width=1280;o->desktop_height=720;o->scaling=GAME_SCALING_INTEGER;o->view=GAME_VIEW_DESKTOP;
  o->show_fps=1;o->cpu=GAME_CPU_TRANSLATOR;o->thread_scheduling=1;o->shared_input=1;o->fast_clock=1;
  strcpy(o->env[0],"DXVK_LOG_LEVEL=none");strcpy(o->env[1],"PW_NATIVE_PROFILE=1");o->env_count=2;
 }
 if(variant==5){   /* every string at its limit: the record still fits GAME_PROFILE_RECORD_MAX */
  char exe[GAME_PROFILE_PATH];memset(exe,'a',sizeof(exe));memcpy(exe+sizeof(exe)-5,".exe",5);
  strcpy(p->executable,exe);strcpy(p->unwrapped,exe);strcpy(p->detected.executable,exe);
  memset(p->working_dir,'w',sizeof(p->working_dir)-1);p->working_dir[sizeof(p->working_dir)-1]=0;
  memcpy(p->detected.working_dir,p->working_dir,sizeof(p->working_dir));
  memset(p->arguments,'x',sizeof(p->arguments)-1);p->arguments[sizeof(p->arguments)-1]=0;memcpy(p->detected.arguments,p->arguments,sizeof(p->arguments));
  memset(p->compat_note,'n',sizeof(p->compat_note)-1);p->compat_note[sizeof(p->compat_note)-1]=0;memcpy(p->detected.note,p->compat_note,sizeof(p->compat_note));
  memset(p->wine_channels,'+',GAME_WINE_CHANNELS-1);p->wine_channels[GAME_WINE_CHANNELS-1]=0;   /* record version 10 */
  GameRuntimeOptions *o=&p->runtime;o->env_count=GAME_PROFILE_ENV;
  for(unsigned i=0;i<GAME_PROFILE_ENV;++i){
   char *e=o->env[i];memset(e,0,GAME_PROFILE_ENV_ENTRY);memset(e,'A',PROSPERO_ENV_NAME-1);memcpy(e,"PW_",3);e[3]=(char)('0'+i);
   e[PROSPERO_ENV_NAME-1]='=';memset(e+PROSPERO_ENV_NAME,'v',PROSPERO_ENV_VALUE-1);
  }
 }
}
static int write_file(const char *path,const void *data,size_t n){FILE *f=fopen(path,"wb");if(!f)return -1;size_t w=fwrite(data,1,n,f);fclose(f);return w==n?0:-1;}
static int detect(const char *scenario,GameProfile *p){
 static PeImage img;static PeLaunchChoice launch;static SteamStubInfo stub;GameDetection d;
 memset(&img,0,sizeof(img));memset(&launch,0,sizeof(launch));memset(&stub,0,sizeof(stub));memset(&d,0,sizeof(d));
 img.arch=64;img.import_flags=PE_IMPORT_D3D11|PE_IMPORT_DXGI|PE_IMPORT_STEAM_API64;
 strcpy(launch.executable,"bin/Game.exe");strcpy(launch.arguments,"-windowed");strcpy(launch.working_dir,"bin");launch.confidence=2;
 d.image=&img;d.launch=&launch;
 if(!strcmp(scenario,"none")){d.launch=NULL;d.image=NULL;}
 else if(!strcmp(scenario,"dll"))img.is_dll=1;
 else if(!strcmp(scenario,"arm"))img.arch=0;
 else if(!strcmp(scenario,"anticheat"))launch.role=PE_ROLE_ANTICHEAT;
 else if(!strcmp(scenario,"anticheat_import"))img.import_flags|=PE_IMPORT_ANTICHEAT;
 else if(!strcmp(scenario,"ubisoft"))img.import_flags|=PE_IMPORT_UBISOFT;
 else if(!strcmp(scenario,"opengl_nodrm")){img.import_flags=PE_IMPORT_OPENGL;img.arch=32;}
 else if(!strcmp(scenario,"steam_api_file")){img.import_flags=PE_IMPORT_D3D12;d.steam_api_present=1;}
 else if(!strcmp(scenario,"dotnet")){img.is_dotnet=1;img.import_flags=PE_IMPORT_MSCOREE;}
 /* Default controls (game_profile_preset_for_imports). Kao 2000: DirectDraw (bundled wrapper) + DirectInput, no XInput. */
 else if(!strcmp(scenario,"old_ddraw")){img.arch=32;img.import_flags=PE_IMPORT_DDRAW|PE_IMPORT_DINPUT;}
 else if(!strcmp(scenario,"old_d3d8")){img.arch=32;img.import_flags=PE_IMPORT_D3D8;}
 else if(!strcmp(scenario,"old_dinput")){img.arch=32;img.import_flags=PE_IMPORT_DINPUT|PE_IMPORT_STEAM_API;}
 else if(!strcmp(scenario,"dinput_d3d9")){img.arch=32;img.import_flags=PE_IMPORT_D3D9|PE_IMPORT_DINPUT;}
 else if(!strcmp(scenario,"ddraw_xinput")){img.arch=32;img.import_flags=PE_IMPORT_DDRAW|PE_IMPORT_XINPUT;}
 else if(!strcmp(scenario,"no_imports")){img.import_flags=0;}
 /* Native DualSense signals (per-game default pad). */
 else if(!strcmp(scenario,"sdl")){img.import_flags=PE_IMPORT_D3D11|PE_IMPORT_SDL|PE_HINT_SDL_PS5;}
 else if(!strcmp(scenario,"scepad")){img.import_flags=PE_IMPORT_D3D12|PE_IMPORT_XINPUT|PE_IMPORT_SCE_PAD;}
 else if(!strcmp(scenario,"unity_input")){img.import_flags=PE_HINT_UNITY_INPUT|PE_HINT_UNITY_DUALSENSE;}
 else if(!strcmp(scenario,"rewired")){img.import_flags=PE_IMPORT_D3D11|PE_HINT_REWIRED|PE_HINT_REWIRED_DUALSENSE;}
 else if(!strcmp(scenario,"sdl_ddraw")){img.arch=32;img.import_flags=PE_IMPORT_DDRAW|PE_IMPORT_SDL|PE_HINT_SDL_PS5;}
 /* The library alone (no DualSense support in that build): old SDL2 (Trine 2), Unity Input System / Rewired without it. */
 else if(!strcmp(scenario,"sdl_old")){img.arch=32;img.import_flags=PE_IMPORT_D3D9|PE_IMPORT_SDL;}
 else if(!strcmp(scenario,"unity_plain")){img.import_flags=PE_IMPORT_D3D11|PE_HINT_UNITY_INPUT;}
 else if(!strcmp(scenario,"rewired_plain")){img.import_flags=PE_IMPORT_D3D11|PE_HINT_REWIRED;}
 else if(!strncmp(scenario,"stub",4)){
  d.stub=&stub;stub.arch=32;stub.app_id=480;
  if(!strcmp(scenario,"stub21")){stub.variant=STEAMSTUB_V21;stub.reason=STEAMSTUB_REASON_VARIANT;}
  else if(!strcmp(scenario,"stub_tls")){stub.variant=STEAMSTUB_V31;stub.arch=64;stub.via_tls=1;stub.reason=STEAMSTUB_REASON_TLS;}
  else if(!strcmp(scenario,"stub_unknown")){stub.variant=STEAMSTUB_UNKNOWN;stub.reason=STEAMSTUB_REASON_UNKNOWN;}
  else if(!strcmp(scenario,"stub31")){stub.variant=STEAMSTUB_V31;stub.unwrap_supported=1;}
  else if(!strcmp(scenario,"stub31_unwrapped")){stub.variant=STEAMSTUB_V31;stub.unwrap_supported=1;d.unwrapped="bin/Game.ps5steam.exe";}
  else if(!strcmp(scenario,"stub21_unwrapped_bad")){stub.variant=STEAMSTUB_V21;d.unwrapped="../escape.exe";}
  else return -2;
 }else if(strcmp(scenario,"game"))return -2;
 return game_profile_apply_detection(p,&d);
}
int main(int argc,char **argv){
 if(argc<2)return 2;
 GameProfile p;
 if(!strcmp(argv[1],"defaults")&&argc==3){game_profile_init(&p,(uint32_t)atoi(argv[2]));printf("{\"valid\":%d,\"profile\":",game_profile_validate(&p));print_profile(&p);printf("}\n");return 0;}
 if(!strcmp(argv[1],"preset")&&argc==3){
  game_profile_init(&p,10);int rc=game_profile_apply_preset(&p,atoi(argv[2]));printf("{\"rc\":%d,\"valid\":%d,\"profile\":",rc,game_profile_validate(&p));print_profile(&p);printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"tokens")){
  unsigned ok=0,valid=0;char t[32];uint16_t back;
  for(unsigned b=0;b<=0x200;++b){if(game_binding_token((uint16_t)b,t,sizeof(t)))continue;++valid;if(!game_binding_parse(t,&back)&&back==b)++ok;}
  printf("{\"valid\":%u,\"roundtrip\":%u,\"small\":%d}\n",valid,ok,game_binding_token(0x5B,t,4));return 0;
 }
 if(!strcmp(argv[1],"parse")){
  printf("[");for(int i=2;i<argc;++i){uint16_t v=0;int rc=game_binding_parse(argv[i],&v);printf("%s[%d,%u]",i>2?",":"",rc,rc?0u:v);}printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"encode")&&argc==5){
  sample(&p,(uint32_t)atoi(argv[2]),atoi(argv[3]));unsigned char buf[GAME_PROFILE_RECORD_MAX];size_t n=0;
  int rc=game_profile_encode(&p,buf,sizeof(buf),&n);if(!rc&&write_file(argv[4],buf,n))return 3;
  GameProfile q;int back=rc?-1:game_profile_decode(buf,n,&q);int same=!back&&!memcmp(&p,&q,sizeof(p));
  unsigned char small[64];size_t m;int tight=game_profile_encode(&p,small,sizeof(small),&m);
  printf("{\"rc\":%d,\"size\":%zu,\"decoded\":%d,\"identical\":%d,\"small\":%d,\"small_errno\":%d}\n",rc,n,back,same,tight,tight?errno:0);return 0;
 }
 if(!strcmp(argv[1],"decode")&&argc==3){
  FILE *f=fopen(argv[2],"rb");if(!f)return 3;unsigned char buf[8192];size_t n=fread(buf,1,sizeof(buf),f);fclose(f);
  memset(&p,0x5a,sizeof(p));int rc=game_profile_decode(buf,n,&p);printf("{\"rc\":%d,\"errno\":%d",rc,rc?errno:0);
  if(!rc){printf(",\"profile\":");print_profile(&p);}printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"sud_runtime")){   /* 1.4.5 review: game_runtime_has_sud on argv[2..] */
  printf("[");for(int i=2;i<argc;++i)printf("%s%d",i>2?",":"",game_runtime_has_sud(argv[i]));printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"invalid")){
  /* Each case breaks one field of a valid sample; all must be rejected. */
  int results[81];int n=0;
  for(int c=0;c<79;++c){
   sample(&p,77,c>=30?4:1);
   switch(c){
    case 0:p.appid=0;break;case 1:p.overrides=64;break;case 2:p.arch=16;break;case 3:p.graphics=7;break;case 4:p.input_mode=5;break;
    case 5:p.preset=4;break;case 6:p.mouse_stick=3;break;case 7:p.deadzone=51;break;case 8:p.favorite=2;break;case 9:p.compat=4;break;
    case 10:p.reason=7;break;case 11:p.drm=6;break;case 12:p.mouse_speed=0;break;case 13:p.mouse_speed=20001;break;
    case 14:p.buttons[3]=0xFF;break;case 15:p.stick_keys[2]=0x109;break;case 16:strcpy(p.executable,"../x.exe");break;
    case 17:strcpy(p.executable,"bin/game.dll");break;case 18:strcpy(p.working_dir,"C:\\x");break;case 19:strcpy(p.arguments,"a\nb");break;
    case 20:memset(p.compat_note,'x',sizeof(p.compat_note));break;case 21:strcpy(p.compat_note,"\xC3\x28");break;
    case 22:p.detected.role=9;break;case 23:p.detected.steamstub_variant=7;break;case 24:strcpy(p.detected.working_dir,"/abs");break;
    case 25:strcpy(p.unwrapped,"bin\\x.exe");break;case 26:p.detected_valid=2;break;case 27:strcpy(p.arguments,"\xED\xA0\x80");break;
    case 28:p.detected.arch=63;break;case 29:p.ddraw=2;break;
    /* runtime options (version 3) */
    case 30:p.runtime.desktop_width=100;break;case 31:p.runtime.desktop_height=0;break;case 32:p.runtime.scaling=3;break;
    case 33:p.runtime.view=2;break;case 34:p.runtime.show_fps=3;break;case 35:p.runtime.cpu=3;break;case 36:p.runtime.fast_clock=2;break;
    case 37:p.runtime.env_count=6;break;case 38:strcpy(p.runtime.env[1],"WINEDEBUG=+all");break;
    case 39:strcpy(p.runtime.env[1],"DXVK_LOG_LEVEL=info");break;case 40:strcpy(p.runtime.env[1],"DXVK_HUD=fps");break;
    case 41:strcpy(p.runtime.env[3],"PW_X=1");break;case 42:strcpy(p.runtime.env[1],"PW_X=a b");break;
    case 43:strcpy(p.runtime.env[1],"PW_VK_BATCH=0");break;
    case 44:p.cloud_off=2;break;   /* version 4 */
    case 45:p.steam_mode=3;break;  /* version 5 */
    case 46:p.wine_debug=3;break;  /* version 6 */
    case 47:p.trigger_deadzone=51;break;case 48:p.rumble=101;break;case 49:p.deadzone=90;break;   /* version 7 */
    case 50:p.language=GAME_LANGUAGE_CHOICES;break;   /* version 8 */
    case 51:p.trigger_rumble=101;break;case 52:p.trigger_resistance=101;break;case 53:p.light_bar=GAME_LIGHT_COUNT;break;   /* version 9 */
    case 54:p.input_switch=2;break;case 55:p.switch_preset=3;break;
    case 56:p.runtime.show_fps=GAME_FPS_EXTENDED;strcpy(p.runtime.env[1],"DXVK_HUD=fps");break;   /* HUD by hand next to the overlay */
    case 57:{GameRuntimeOptions *o=&p.runtime;o->show_fps=GAME_FPS_EXTENDED;o->env_count=GAME_PROFILE_ENV;   /* no line left for DXVK_HUD */
     for(unsigned i=2;i<GAME_PROFILE_ENV;++i)snprintf(o->env[i],sizeof(o->env[i]),"PW_X%u=1",i);break;}
    case 58:strcpy(p.wine_channels,"+Reg");break;case 59:strcpy(p.wine_channels,"+reg seh");break;   /* version 10 */
    case 60:memset(p.wine_channels,'a',sizeof(p.wine_channels));break;
    case 61:p.players=5;break;case 62:p.audio=3;break;case 63:p.refresh=3;break;case 64:p.overlay=3;break;   /* version 12 */
    case 65:p.guard=2;break;case 66:p.no_frame=4;break;
    case 67:p.children=2;break;case 68:p.detected.graphics=GAME_GRAPHICS_WINED3D;break;   /* version 13: never detected */
    case 69:p.dxvk=1;break;case 70:p.dxvk=4;break;   /* version 14: GAME_DXVK_DEFAULT or GAME_DXVK_3 only */
    case 71:p.d3dx=3;break;   /* version 15: GAME_D3DX_* only */
    case 72:p.fps_limit=GAME_FPS_LIMIT_COUNT;break;case 73:p.fps_limit=0xff;break;   /* the sidecar's: GAME_FPS_LIMIT_* only */
    case 74:p.cloud_on=2;break;case 75:p.cloud_on=1;p.cloud_off=1;break;   /* 1.4.3: 0/1, never with cloud_off */
    case 76:p.sud=2;break;case 77:p.cpu_cores=GAME_CPU_CORES_COUNT;break;case 78:p.cpu_cores=0xff;break;   /* 1.4.5: "<stem>.d.bin" */
   }
   results[n++]=game_profile_validate(&p);
  }
  sample(&p,77,1);results[n++]=game_profile_validate(&p);
  sample(&p,77,4);results[n++]=game_profile_validate(&p);
  printf("[");for(int i=0;i<n;++i)printf("%s%d",i?",":"",results[i]);printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"wine_channels")){
  /* channel list of every level (and one past them), and whether each passes the [debug] winedebug check */
  printf("[");for(int l=0;l<=3;++l){const char *c=game_wine_debug_channels(l);printf("%s[",l?",":"");if(c)js(c);else printf("null");printf(",%d]",prospero_winedebug_check(c));}
  printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"own_channels")){
  /* "Własne kanały Wine" win over the level; an invalid list gives none (the title's default) */
  game_profile_init(&p,77);p.wine_debug=GAME_WINE_DEBUG_VERBOSE;
  static const char *const lists[3]={"+reg,+seh","+REG",""};printf("[");
  for(int i=0;i<3;++i){strcpy(p.wine_channels,lists[i]);const char *c=game_profile_wine_channels(&p);if(i)putchar(',');if(c)js(c);else printf("null");}
  printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"detect")&&argc==3){
  game_profile_init(&p,220);int rc=detect(argv[2],&p);printf("{\"rc\":%d,\"valid\":%d,\"profile\":",rc,game_profile_validate(&p));print_profile(&p);print_events();printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"preset_for")){
  printf("[[");for(int i=2;i<argc;++i)printf("%s%d",i>2?",":"",game_profile_preset_for_imports((uint32_t)strtoul(argv[i],NULL,0)));
  game_profile_init(&p,5);printf("],%d]\n",game_profile_default_preset(&p));return 0;
 }
 if(!strcmp(argv[1],"input_effective")){
  /* [default, mode without the runtime's DualSense, mode with it] per profile: fresh, modern detection,
   * old DirectDraw game (keyboard), the player's Xbox pad, the player's DualSense, a custom mapping, then
   * games with native DualSense signals (SDL, libScePad, Unity Input System, Rewired), an SDL game the
   * player set to the Xbox pad, and an old DirectDraw game that ships SDL (keyboard default stays). */
  GameProfile q[11];for(int i=0;i<11;++i)game_profile_init(&q[i],220);
  (void)detect("dinput_d3d9",&q[1]);(void)detect("old_ddraw",&q[2]);q[3].overrides=GAME_OVERRIDE_INPUT;
  q[4].overrides=GAME_OVERRIDE_INPUT;q[4].input_mode=GAME_INPUT_DUALSENSE;q[5].preset=GAME_PRESET_CUSTOM;
  (void)detect("sdl",&q[6]);(void)detect("scepad",&q[7]);(void)detect("unity_input",&q[8]);(void)detect("rewired",&q[9]);
  (void)detect("sdl",&q[10]);q[10].overrides|=GAME_OVERRIDE_INPUT;
  printf("[");for(int i=0;i<11;++i)printf("%s[%d,%d,%d]",i?",":"",game_profile_input_default(&q[i]),game_profile_input_mode(&q[i],0),game_profile_input_mode(&q[i],1));
  GameProfile o;game_profile_init(&o,220);(void)detect("sdl_ddraw",&o);
  printf(",[%d,%d,%d],[%d,%d,%d]]\n",game_profile_input_default(&o),game_profile_input_mode(&o,0),game_profile_input_mode(&o,1),
   game_profile_input_default(NULL),game_profile_input_mode(NULL,0),game_profile_input_mode(NULL,1));return 0;
 }
 if(!strcmp(argv[1],"pad_default")){
  /* [appid, scenario] pairs -> [native, mode without the runtime's DualSense, mode with it] (known lists, markers). */
  printf("[");
  for(int i=2;i+1<argc;i+=2){
   game_profile_init(&p,(uint32_t)strtoul(argv[i],NULL,10));int rc=strcmp(argv[i+1],"-")?detect(argv[i+1],&p):0;
   printf("%s[%d,%d,%d,%d]",i>2?",":"",rc,game_profile_dualsense_native(&p),game_profile_input_mode(&p,0),game_profile_input_mode(&p,1));
  }
  printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"pad_exe")){
  /* [appid, executable, detected executable or "-"] -> [known, native, mode with the runtime's DualSense, signals]. */
  printf("[");
  for(int i=2;i+2<argc;i+=3){
   game_profile_init(&p,(uint32_t)strtoul(argv[i],NULL,10));(void)detect("game",&p);
   if(strcmp(argv[i+2],"-"))snprintf(p.detected.executable,sizeof(p.detected.executable),"%s",argv[i+2]);
   if(strcmp(argv[i+1],"-"))snprintf(p.executable,sizeof(p.executable),"%s",argv[i+1]);
   printf("%s[%d,%d,%d,%u]",i>2?",":"",game_profile_pad_known(&p),game_profile_dualsense_native(&p),game_profile_input_mode(&p,1),game_profile_pad_signals(&p));
  }
  printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"pad_signals")){
  /* scenario -> signals of the detection (appid 220), then the known lists: Trine 2, Steam's God of War. */
  printf("[");for(int i=2;i<argc;++i){game_profile_init(&p,220);(void)detect(argv[i],&p);printf("%s%u",i>2?",":"",game_profile_pad_signals(&p));}
  game_profile_init(&p,35720);(void)detect("sdl",&p);printf(",%u",game_profile_pad_signals(&p));
  game_profile_init(&p,1593500);printf(",%u,%u]\n",game_profile_pad_signals(&p),game_profile_pad_signals(NULL));return 0;
 }
 if(!strcmp(argv[1],"light_bar")){
  printf("[");for(int c=-1;c<=GAME_LIGHT_COUNT;++c){printf("%s[%d,",c>-1?",":"",(int)game_light_bar_rgb(c));js(game_light_bar_label(c));printf("]");}printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"input_choice")){
  /* The player's controls survive a detection that would pick the keyboard; a reset restores that default. */
  game_profile_init(&p,220);(void)game_profile_apply_preset(&p,GAME_PRESET_WASD_MOUSE);p.overrides=GAME_OVERRIDE_INPUT;p.deadzone=40;
  (void)detect("old_ddraw",&p);printf("{\"kept\":");print_profile(&p);
  game_profile_reset_overrides(&p,GAME_OVERRIDE_INPUT);printf(",\"reset\":");print_profile(&p);
  (void)detect("dinput_d3d9",&p);printf(",\"modern\":");print_profile(&p);printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"overrides")){
  game_profile_init(&p,220);(void)detect("game",&p);
  strcpy(p.executable,"bin/Other.exe");strcpy(p.arguments,"-user");strcpy(p.working_dir,"");p.graphics=GAME_GRAPHICS_OPENGL;
  (void)game_profile_apply_preset(&p,GAME_PRESET_WASD_MOUSE);p.deadzone=40;p.compat=GAME_COMPAT_WORKS;strcpy(p.compat_note,"działa");
  p.overrides=GAME_OVERRIDE_ALL;
  (void)detect("stub21",&p);
  printf("{\"after_redetect\":");print_profile(&p);
  game_profile_reset_overrides(&p,GAME_OVERRIDE_EXECUTABLE|GAME_OVERRIDE_INPUT|GAME_OVERRIDE_COMPAT);
  printf(",\"after_reset\":");print_profile(&p);
  game_profile_reset_overrides(&p,GAME_OVERRIDE_ALL);printf(",\"after_reset_all\":");print_profile(&p);
  game_profile_mark_played(&p,0);game_profile_mark_played(&p,1761300123ull);printf(",\"played\":%llu,\"valid\":%d}\n",(unsigned long long)p.last_played,game_profile_validate(&p));return 0;
 }
 if(!strcmp(argv[1],"choices")){
  /* Editor choices: executable/arguments/working directory overrides and "automatic" over a detection. */
  game_profile_init(&p,220);(void)detect("game",&p);
  int r[12];int k=0;
  r[k++]=game_profile_set_executable(&p,"tools/Other.exe",32);printf("{\"exe\":");print_profile(&p);
  r[k++]=game_profile_set_arguments(&p,"-mode \"a b\"");r[k++]=game_profile_set_working_dir(&p,"tools");printf(",\"all\":");print_profile(&p);
  (void)detect("game",&p);printf(",\"redetect\":");print_profile(&p);
  r[k++]=game_profile_set_working_dir(&p,NULL);printf(",\"dir_auto\":");print_profile(&p);
  r[k++]=game_profile_set_executable(&p,"bin/Game.exe",64);printf(",\"exe_detected\":");print_profile(&p);
  r[k++]=game_profile_set_executable(&p,NULL,0);r[k++]=game_profile_set_arguments(&p,NULL);printf(",\"auto\":");print_profile(&p);
  r[k++]=game_profile_set_executable(&p,"../x.exe",64);r[k++]=game_profile_set_executable(&p,"bin/x.dll",64);
  r[k++]=game_profile_set_arguments(&p,"a\tb");r[k++]=game_profile_set_working_dir(&p,"/abs");r[k++]=game_profile_set_executable(&p,"bin/Game.exe",16);
  printf(",\"rc\":[");for(int i=0;i<k;++i)printf("%s%d",i?",":"",r[i]);printf("],\"valid\":%d}\n",game_profile_validate(&p));return 0;
 }
 if(!strcmp(argv[1],"env")){
  /* env <show_fps> then ops: "set:<slot>:<entry>" / "del:<slot>" / "fps:<0|1>"; prints rc,code per op and the list. */
  game_profile_init(&p,220);p.runtime.show_fps=(uint8_t)atoi(argv[2]);
  printf("{\"ops\":[");
  for(int i=3;i<argc;++i){
   int rc=0,code=0;
   if(!strncmp(argv[i],"set:",4)){unsigned slot=(unsigned)atoi(argv[i]+4);const char *e=strchr(argv[i]+4,':');rc=game_profile_set_env(&p,slot,e?e+1:"",&code);}
   else if(!strncmp(argv[i],"del:",4))rc=game_profile_set_env(&p,(unsigned)atoi(argv[i]+4),NULL,&code);
   else if(!strncmp(argv[i],"fps:",4)){uint8_t old=p.runtime.show_fps;p.runtime.show_fps=(uint8_t)atoi(argv[i]+4);rc=game_profile_validate(&p);if(rc)p.runtime.show_fps=old;}
   printf("%s[%d,%d]",i>3?",":"",rc,code);
  }
  printf("],\"valid\":%d,\"profile\":",game_profile_validate(&p));print_profile(&p);printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"save")&&argc==5){
  PrivateStore s;if(game_profile_store_open(&s,argv[2])){printf("{\"open\":-1,\"errno\":%d}\n",errno);return 0;}
  sample(&p,(uint32_t)atoi(argv[3]),atoi(argv[4]));int rc=game_profile_save(&s,&p);int error=errno;private_store_close(&s);
  printf("{\"rc\":%d,\"errno\":%d",rc,rc?error:0);print_events();printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"args_record")&&argc==5){
  /* 1.4.3 "Parametry uruchomienia" for every provider: the player's arguments in the same record field and override bit as in
   * 1.4.2 (no new version, no sidecar): save <store> <appid> <arguments>, then load it back and print the record version. */
  PrivateStore s;if(game_profile_store_open(&s,argv[2])){printf("{\"open\":-1}\n");return 0;}
  game_profile_init(&p,(uint32_t)strtoul(argv[3],NULL,10));int set=game_profile_set_arguments(&p,argv[4]);
  unsigned char rec[GAME_PROFILE_RECORD_MAX];size_t n=0;int enc=game_profile_encode(&p,rec,sizeof(rec),&n);
  int saved=game_profile_save(&s,&p);GameProfile q;int loaded=game_profile_load(&s,p.appid,&q);
  int reset=game_profile_set_arguments(&q,NULL);private_store_close(&s);
  GameProfile r;int again=-1;
  if(!game_profile_store_open(&s,argv[2])){again=game_profile_load(&s,p.appid,&r);private_store_close(&s);}
  printf("{\"set\":%d,\"encode\":%d,\"version\":%u,\"saved\":%d,\"loaded\":%d,\"again\":%d,\"arguments\":\"%s\",\"overrides\":%u,"
         "\"after_reset\":\"%s\",\"reset_overrides\":%u,\"reset\":%d}\n",set,enc,enc?0u:(unsigned)(rec[8]|rec[9]<<8|rec[10]<<16|(unsigned)rec[11]<<24),
         saved,loaded,again,again==0?r.arguments:"",(unsigned)(again==0?r.overrides:0u),q.arguments,(unsigned)q.overrides,reset);
  return 0;
 }
 if(!strcmp(argv[1],"batch_save")&&argc==5){
  /* 1.4.3 review fix: a local game whose target is a Windows batch file. mode "chosen": the player picked run.bat (detected
   * game.exe); "detected": the check found start.bat (no choice); "both": picked run.bat, detected start.bat. Saves with the
   * arguments "-x", loads back and prints the restored targets. Integration (int143): "all" = "both" + "Limit klatek" 40 +
   * "Synchronizacja z chmurą: Włączona", every sidecar setting in one version 4 file. */
  PrivateStore s;if(game_profile_store_open(&s,argv[2])){printf("{\"open\":-1}\n");return 0;}
  /* 1.4.4: "allhz" = "all" + "Wyjście 120 Hz: Wyłączone" ("<stem>.y.bin" beside the version 4 sidecar) */
  int hz=!strcmp(argv[4],"allhz");game_profile_init(&p,(uint32_t)strtoul(argv[3],NULL,10));int all=hz||!strcmp(argv[4],"all");const char *mode=all?"both":argv[4];
  p.detected_valid=1;strcpy(p.detected.executable,!strcmp(mode,"chosen")?"bin/game.exe":"start.bat");
  int set=game_profile_set_executable(&p,NULL,0);
  if(strcmp(mode,"detected")&&!set)set=game_profile_set_executable(&p,"tools/run.bat",0);
  if(!set)set=game_profile_set_arguments(&p,"-x");
  if(all){p.fps_limit=GAME_FPS_LIMIT_40;p.cloud_on=1;}
  if(hz)p.refresh=GAME_REFRESH_OFF;
  int saved=game_profile_save(&s,&p);GameProfile q;memset(&q,0,sizeof(q));int loaded=game_profile_load(&s,p.appid,&q);private_store_close(&s);
  printf("{\"set\":%d,\"saved\":%d,\"loaded\":%d,\"executable\":",set,saved,loaded);js(q.executable);
  printf(",\"detected\":");js(q.detected.executable);printf(",\"arguments\":");js(q.arguments);
  printf(",\"overrides\":%u,\"fps_limit\":%u,\"cloud_on\":%u,\"refresh\":%u,\"same\":%d}\n",(unsigned)q.overrides,q.fps_limit,q.cloud_on,q.refresh,
         !loaded&&!memcmp(&p,&q,sizeof(p)));
  return 0;
 }
 if(!strcmp(argv[1],"save_invalid")&&argc==3){
  PrivateStore s;if(game_profile_store_open(&s,argv[2]))return 3;sample(&p,5,1);p.deadzone=200;int rc=game_profile_save(&s,&p);int error=errno;private_store_close(&s);
  printf("{\"rc\":%d,\"errno\":%d}\n",rc,error);return 0;
 }
 if(!strcmp(argv[1],"load")&&argc==4){
  PrivateStore s;if(game_profile_store_open(&s,argv[2])){printf("{\"open\":-1,\"errno\":%d}\n",errno);return 0;}
  int rc=game_profile_load(&s,(uint32_t)atoi(argv[3]),&p);int error=errno;private_store_close(&s);
  printf("{\"rc\":%d,\"errno\":%d",rc,rc<0?error:0);if(rc>=0){printf(",\"profile\":");print_profile(&p);}print_events();printf("}\n");return 0;
 }
 if(!strcmp(argv[1],"remove")&&argc==4){
  PrivateStore s;if(game_profile_store_open(&s,argv[2]))return 3;int rc=game_profile_remove(&s,(uint32_t)atoi(argv[3]));private_store_close(&s);printf("{\"rc\":%d}\n",rc);return 0;
 }
 if(!strcmp(argv[1],"nulls")){
  PrivateStore s;printf("[%d,%d,%d,%d,%d,%d]\n",game_profile_store_open(&s,"relative"),game_profile_apply_detection(NULL,NULL),game_profile_validate(NULL),
   game_profile_decode(NULL,0,&p),game_profile_apply_preset(&p,0),game_profile_load(NULL,1,&p));
  return 0;
 }
 return 2;
}
