/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Persistent per-game profile: executable, arguments, runtime options | Trwały profil gry: plik startowy, argumenty, opcje runtime */
#include "game_profile.h"
#include "local_batch.h"
#include "diagnostics.h"
#include "game_id.h"
#include "i18n_code.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* Record v1 (little endian): "PS5GPRF\0" @0, u32 version @8, u32 total size @12,
 * u32 appid @16, u32 CRC-32 (zlib) of bytes 0..19 and 24..size @20, payload @24 (see encode()).
 * v2: identical layout, byte @39 (padding, 0 in v1) = ddraw. Written only when ddraw is set.
 * v3: v2 + the runtime options block after the detection strings (u16 desktop width, u16 height,
 * u8 scaling, view, show_fps, cpu, thread_scheduling, shared_input, fast_clock, env count, then
 * the env strings). Written only when a runtime option differs from its default.
 * v4: v3 + u8 cloud_off after the runtime options block. Written only when Steam Cloud is off.
 * v5: v4 + u8 steam_mode. Written only when the player chose the Steam emulation.
 * v6: v5 + u8 wine_debug. Written only when the Wine diagnostic log is on.
 * v7: v6 + u8 trigger_deadzone, u8 rumble; the deadzone byte @33 is 0..50 with 0 = the runtime's own. Written only when
 * a dead zone is set or the rumble is below 100. Read from v1-v6: deadzone 20 (the old, never applied default) -> 0,
 * above 50 -> 50; trigger 0, rumble 100.
 * v8: v7 + u8 language (settings index, 0 = the default). Written only when the player chose a language; v1-v7 read
 * as 0 ("Domyślny").
 * v9: v8 + u8 trigger_rumble, trigger_resistance, light_bar, input_switch, switch_preset; the show_fps byte may be 2
 * (GAME_FPS_EXTENDED, refused in v3-v8). Written only when one of them is set; v1-v8 read as 0.
 * v10: v9 + string wine_channels ("Własne kanały Wine", prospero_winedebug_check). Written only when set; v1-v9 read as "".
 * v11: v10 layout, the string always present ("" allowed); binding words may be GAME_BIND_MOUSE_X1..WHEEL_RIGHT (runtime .6
 * mouse_wheel). Written only when a binding uses one of them; v1-v10 with such a binding are corrupt.
 * v12: v11 + u8 players, audio, refresh, overlay, guard, no_frame (runtime .19); input_mode may be 4 (GAME_INPUT_PLAYSTATION).
 * Written only when one of them is set or the mode is PlayStation; v1-v11 read as 0 and refuse mode 4.
 * v13: v12 + u8 children (runtime .23, C39); graphics may be 5 (wined3d) or 6 (2d), refused in v1-v12. Written only when one
 * of them is used; v1-v12 read children as 0.
 * v14: v13 + u8 dxvk (runtime .23, C37: GAME_DXVK_DEFAULT or GAME_DXVK_3). Written only when set; v1-v13 read it as 0.
 * v15: v14 + u8 d3dx (1.2.8: GAME_D3DX_*). Written only when set; v1-v14 read it as 0 (GAME_D3DX_AUTO).
 * Runtime .37 settings (fps_limit) are not in the record: the previous app refuses a newer version and any extra byte, and an
 * app rollback ("Przywróć") must leave every game launchable. They go to the sidecar "<stem>.x.bin" (see sidecar_encode).
 * Likewise a local game's Windows batch target (1.4.3, local_batch; 1.4.2 accepts only .exe paths and would refuse the whole
 * record): game_profile_save writes the record with that executable / detected executable empty (and the executable override
 * off) and keeps the batch paths in the sidecar; 1.4.2 then reads the profile and starts its own default file.
 * Note strings (compat_note, detected note), every version: "#n<code>.<variant>.<arch>" = GAME_NOTE_* (game_profile.h);
 * other text is a note of an older build (a Polish sentence: recognised as its code on read) or free text. */
static const unsigned char MAGIC[8]={'P','S','5','G','P','R','F',0};
enum {STAGE_LOADED=1,STAGE_ABSENT=2,STAGE_CORRUPT=3,STAGE_NEWER=4,STAGE_SAVED=5,STAGE_SAVE_FAILED=6,STAGE_DETECTED=7,STAGE_REMOVED=8};

static const char *const BUTTONS[GAME_PROFILE_BUTTONS]={"cross","circle","square","triangle","l1","r1","l2","r2","l3","r3",
 "up","down","left","right","options","create","touchpad"};
static const uint32_t MASKS[GAME_PROFILE_BUTTONS]={0x4000,0x2000,0x8000,0x1000,0x400,0x800,0x100,0x200,0x2,0x4,
 0x10,0x40,0x80,0x20,0x8,0x1,0x100000};
static const char *const STICKS[GAME_PROFILE_STICK_KEYS]={"left_stick_up","left_stick_down","left_stick_left","left_stick_right",
 "right_stick_up","right_stick_down","right_stick_left","right_stick_right"};
static const struct {const char *name;uint8_t vk;} KEYS[]={
 {"space",0x20},{"enter",0x0D},{"escape",0x1B},{"tab",0x09},{"backspace",0x08},{"shift",0x10},{"ctrl",0x11},{"alt",0x12},
 {"pause",0x13},{"pageup",0x21},{"pagedown",0x22},{"end",0x23},{"home",0x24},{"left",0x25},{"up",0x26},{"right",0x27},
 {"down",0x28},{"insert",0x2D},{"delete",0x2E},{"semicolon",0xBA},{"equals",0xBB},{"comma",0xBC},{"minus",0xBD},
 {"period",0xBE},{"slash",0xBF},{"backquote",0xC0},{"lbracket",0xDB},{"backslash",0xDC},{"rbracket",0xDD},{"quote",0xDE}};
static const char *const MOUSE[9]={"mouse_left","mouse_right","mouse_middle","mouse_x1","mouse_x2","mouse_wheel_up","mouse_wheel_down",
 "mouse_wheel_left","mouse_wheel_right"};

const char *game_button_token(int b){return b>=0&&b<GAME_PROFILE_BUTTONS?BUTTONS[b]:NULL;}
uint32_t game_button_mask(int b){return b>=0&&b<GAME_PROFILE_BUTTONS?MASKS[b]:0;}
const char *game_stick_key_token(int i){return i>=0&&i<GAME_PROFILE_STICK_KEYS?STICKS[i]:NULL;}
static int binding_valid(uint16_t b){return b<=254||(b>=GAME_BIND_MOUSE_LEFT&&b<=GAME_BIND_MOUSE_WHEEL_RIGHT);}
int game_binding_token(uint16_t b,char *out,size_t capacity){
 if(!out||!capacity||!binding_valid(b)){errno=EINVAL;return -1;}
 char text[GAME_BINDING_TOKEN];
 if(!b)snprintf(text,sizeof(text),"none");
 else if(b>=GAME_BIND_MOUSE_LEFT)snprintf(text,sizeof(text),"%s",MOUSE[b-GAME_BIND_MOUSE_LEFT]);
 else if(b>=0x41&&b<=0x5A)snprintf(text,sizeof(text),"%c",(char)('a'+(b-0x41)));
 else if(b>=0x30&&b<=0x39)snprintf(text,sizeof(text),"%c",(char)b);
 else if(b>=0x70&&b<=0x87)snprintf(text,sizeof(text),"f%u",(unsigned)(b-0x6F));
 else{
  text[0]=0;for(size_t i=0;i<sizeof(KEYS)/sizeof(KEYS[0]);++i)if(KEYS[i].vk==b){snprintf(text,sizeof(text),"%s",KEYS[i].name);break;}
  if(!text[0])snprintf(text,sizeof(text),"vk:0x%02x",(unsigned)b);
 }
 if(strlen(text)>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
 strcpy(out,text);return 0;
}
static int hex_digit(char c){if(c>='0'&&c<='9')return c-'0';c=(char)(c|0x20);return c>='a'&&c<='f'?c-'a'+10:-1;}
int game_binding_parse(const char *token,uint16_t *out){
 if(!token||!out){errno=EINVAL;return -1;}
 char t[GAME_BINDING_TOKEN];size_t n=strnlen(token,sizeof(t));if(!n||n>=sizeof(t)){errno=EINVAL;return -1;}
 for(size_t i=0;i<n;++i)t[i]=(char)(token[i]>='A'&&token[i]<='Z'?token[i]|0x20:token[i]);t[n]=0;
 if(!strcmp(t,"none")){*out=0;return 0;}
 for(int i=0;i<9;++i)if(!strcmp(t,MOUSE[i])){*out=(uint16_t)(GAME_BIND_MOUSE_LEFT+i);return 0;}
 if(n==1&&t[0]>='a'&&t[0]<='z'){*out=(uint16_t)(0x41+(t[0]-'a'));return 0;}
 if(n==1&&t[0]>='0'&&t[0]<='9'){*out=(uint16_t)t[0];return 0;}
 if(t[0]=='f'&&n>=2&&n<=3){
  unsigned v=0;for(size_t i=1;i<n;++i){if(t[i]<'0'||t[i]>'9'){v=0;break;}v=v*10+(unsigned)(t[i]-'0');}
  if(v>=1&&v<=24&&t[1]!='0'){*out=(uint16_t)(0x6F+v);return 0;}
 }
 if(!strncmp(t,"vk:0x",5)&&(n==6||n==7)){
  int hi=hex_digit(t[5]),lo=n==7?hex_digit(t[6]):0;
  if(hi>=0&&lo>=0){unsigned v=n==7?(unsigned)(hi*16+lo):(unsigned)hi;if(v>=1&&v<=254){*out=(uint16_t)v;return 0;}}
 }
 for(size_t i=0;i<sizeof(KEYS)/sizeof(KEYS[0]);++i)if(!strcmp(t,KEYS[i].name)){*out=KEYS[i].vk;return 0;}
 errno=EINVAL;return -1;
}
int32_t game_light_bar_rgb(int c){
 static const int32_t rgb[GAME_LIGHT_COUNT]={-1,0x0030FF,0xFF0000,0x00C000,0xFF6000,0xFF2080,0x00C0C0,0x000000};
 return c>=0&&c<GAME_LIGHT_COUNT?rgb[c]:-1;
}
unsigned game_light_bar_key(int c){
 static const unsigned short k[GAME_LIGHT_COUNT]={I18N_MOD_GAME_LIGHT_CONSOLE,I18N_MOD_GAME_LIGHT_BLUE,I18N_MOD_GAME_LIGHT_RED,I18N_MOD_GAME_LIGHT_GREEN,I18N_MOD_GAME_LIGHT_ORANGE,
  I18N_MOD_GAME_LIGHT_PINK,I18N_MOD_GAME_LIGHT_CYAN,I18N_MOD_GAME_LIGHT_OFF};
 return c>=0&&c<GAME_LIGHT_COUNT?k[c]:I18N_KEY_COUNT;
}
unsigned game_input_mode_key(int m){static const unsigned short k[]={I18N_MOD_GAME_INPUT_XINPUT,I18N_MOD_GAME_INPUT_DUALSENSE,I18N_MOD_GAME_INPUT_KEYBOARD_MOUSE,I18N_MOD_GAME_INPUT_MIXED,
 I18N_MOD_GAME_INPUT_PLAYSTATION};return m>=0&&m<=4?k[m]:I18N_KEY_COUNT;}
unsigned game_compat_key(int c){static const unsigned short k[]={I18N_MOD_GAME_COMPAT_UNKNOWN,I18N_MOD_GAME_COMPAT_WORKS,I18N_MOD_GAME_COMPAT_ISSUES,I18N_MOD_GAME_COMPAT_UNSUPPORTED};return c>=0&&c<=3?k[c]:I18N_KEY_COUNT;}
unsigned game_drm_key(int d){
 static const unsigned short k[]={I18N_MOD_GAME_DRM_UNKNOWN,I18N_MOD_GAME_DRM_NONE,I18N_MOD_GAME_DRM_STEAMWORKS,I18N_MOD_GAME_DRM_STEAMSTUB,I18N_MOD_GAME_DRM_UNWRAPPED,I18N_MOD_GAME_DRM_UNSUPPORTED};
 return d>=0&&d<=5?k[d]:I18N_KEY_COUNT;
}
static const char *label(unsigned k){return k<I18N_KEY_COUNT?i18n_text(k):"?";}
const char *game_light_bar_label(int c){return label(game_light_bar_key(c));}
const char *game_input_mode_label(int m){return label(game_input_mode_key(m));}
const char *game_graphics_token(int g){static const char *const l[GAME_GRAPHICS_CHOICES]={"auto","dxvk","opengl","gdi","d3d12","wined3d","2d"};
 return g>=0&&g<(int)GAME_GRAPHICS_CHOICES?l[g]:NULL;}
const char *game_preset_token(int p){static const char *const l[]={"custom","xinput","wasd-mouse","arrows"};return p>=0&&p<=3?l[p]:NULL;}
const char *game_compat_label(int c){return label(game_compat_key(c));}
const char *game_drm_label(int d){return label(game_drm_key(d));}

/* ---- compatibility notes ---- */
static const char *variant_name(int v){static const char *const n[]={"","1.0","2.0","2.1","3.0","3.1","?"};return v>=0&&v<=6?n[v]:"?";}
unsigned game_note_key(int code){
 static const unsigned short k[GAME_NOTE_COUNT]={I18N_KEY_COUNT,I18N_MOD_GAME_NOTE_NO_EXECUTABLE,I18N_MOD_GAME_NOTE_DLL,I18N_MOD_GAME_NOTE_ARCHITECTURE,
  I18N_MOD_GAME_NOTE_ANTICHEAT,I18N_MOD_GAME_NOTE_LAUNCHER,I18N_MOD_GAME_NOTE_STEAMSTUB_UNKNOWN,I18N_MOD_GAME_NOTE_STEAMSTUB,I18N_MOD_GAME_NOTE_STEAMSTUB_TLS,
  I18N_MOD_GAME_NOTE_DOTNET,I18N_MOD_GAME_NOTE_SESSION_CRASH,I18N_MOD_GAME_NOTE_SESSION_NO_FRAME,I18N_MOD_GAME_NOTE_SESSION_START_FAILED,
  I18N_MOD_GAME_NOTE_SESSION_CLOSE_TIMEOUT,I18N_MOD_GAME_NOTE_DENUVO};
 return code>0&&code<GAME_NOTE_COUNT?k[code]:I18N_KEY_COUNT;
}
static int note_valid(const GameNote *n){return n->code<GAME_NOTE_COUNT&&n->variant<=STEAMSTUB_UNKNOWN&&(n->arch==0||n->arch==32||n->arch==64);}
int game_note_code(const GameNote *n,I18nCode *out){
 if(!out)return -1;i18n_code_clear(out);
 unsigned k=n&&note_valid(n)?game_note_key(n->code):I18N_KEY_COUNT;if(k>=I18N_KEY_COUNT)return -1;
 i18n_code_set(out,k);
 if(n->code==GAME_NOTE_STEAMSTUB||n->code==GAME_NOTE_STEAMSTUB_TLS){i18n_code_str(out,"variant",variant_name(n->variant));i18n_code_str(out,"arch",pe_arch_name(n->arch));}
 return 0;
}
static int note_resolve(int lang,const GameNote *n,char *out,size_t cap){
 if(!out||!cap)return -1;out[0]=0;I18nCode c;
 if(game_note_code(n,&c))return -1;
 return i18n_code_resolve_(lang,&c,out,cap)<0?-1:0;
}
int game_note_builtin(int lang,const GameNote *n,char *out,size_t cap){return note_resolve(lang<0?I18N_LANG_PL:lang,n,out,cap);}
int game_note_text(const GameNote *n,char *out,size_t cap){return note_resolve(-1,n,out,cap);}
void game_note_set(GameNote *n,char *text,size_t cap,int code,int variant,int arch){
 GameNote x={(uint8_t)(code>0&&code<GAME_NOTE_COUNT?code:0),(uint8_t)(variant>=0&&variant<=STEAMSTUB_UNKNOWN?variant:0),(uint8_t)(arch==32||arch==64?arch:0)};
 if(n)*n=x;
 if(text&&cap){text[0]=0;if(x.code)(void)game_note_builtin(I18N_LANG_PL,&x,text,cap);}
}
/* On disk: "#n<code>.<variant>.<arch>". 0 parsed, -1 not a token. */
#define NOTE_TOKEN "#n"
static int note_token(const GameNote *n,char *out,size_t cap){int k=snprintf(out,cap,NOTE_TOKEN "%u.%u.%u",(unsigned)n->code,(unsigned)n->variant,(unsigned)n->arch);return k<0||(size_t)k>=cap?-1:0;}
static int note_untoken(const char *s,GameNote *n){
 unsigned v[3]={0,0,0};if(strncmp(s,NOTE_TOKEN,2))return -1;s+=2;
 for(int i=0;i<3;++i){if(*s<'0'||*s>'9')return -1;unsigned x=0;int d=0;while(*s>='0'&&*s<='9'&&d<3){x=x*10+(unsigned)(*s++-'0');++d;}
  if(*s>='0'&&*s<='9')return -1;v[i]=x;if(i<2){if(*s!='.')return -1;++s;}}
 if(*s)return -1;
 GameNote x={(uint8_t)(v[0]<256?v[0]:255),(uint8_t)(v[1]<256?v[1]:255),(uint8_t)(v[2]<256?v[2]:255)};
 if(!x.code||!note_valid(&x))return -1;*n=x;return 0;
}
/* A note string read from a record: a token -> its code (and the Polish text); a sentence written by an older build -> the
 * code whose built-in Polish text it is; anything else stays text without a code. */
static void note_read(char *text,size_t cap,GameNote *n){
 memset(n,0,sizeof(*n));if(!text[0])return;
 GameNote x;if(!note_untoken(text,&x)){game_note_set(n,text,cap,x.code,x.variant,x.arch);return;}
 if(text[0]=='#'&&text[1]=='n'){text[0]=0;return;}   /* a token of a newer build: no text */
 char t[GAME_PROFILE_NOTE];
 for(int code=1;code<GAME_NOTE_COUNT;++code){
  int stub=code==GAME_NOTE_STEAMSTUB||code==GAME_NOTE_STEAMSTUB_TLS;
  for(int v=stub?1:0;v<=(stub?STEAMSTUB_UNKNOWN:0);++v)for(int a=stub?32:0;a<=(stub?64:0);a+=32){
   GameNote y={(uint8_t)code,(uint8_t)v,(uint8_t)a};
   if(!game_note_builtin(I18N_LANG_PL,&y,t,sizeof(t))&&!strcmp(t,text)){*n=y;return;}
  }
 }
}

/* Wine's syntax: class+channel; err+all/warn+all turn a class on for every channel (a bare "err" would name a channel).
 * Both keep the title's +loaddll,+process (winedebug replaces the title's list). */
const char *game_wine_debug_channels(int level){
 return level==GAME_WINE_DEBUG_BASIC?"err+all,+seh,+loaddll,+process":
        level==GAME_WINE_DEBUG_VERBOSE?"warn+all,+seh,+loaddll,+process,+file,+module":NULL;
}
const char *game_profile_wine_channels(const GameProfile *p){
 if(!p)return NULL;
 if(p->wine_channels[0])return prospero_winedebug_check(p->wine_channels)?p->wine_channels:NULL;
 return game_wine_debug_channels(p->wine_debug);
}

int game_profile_apply_preset(GameProfile *p,int preset){
 if(!p||preset<GAME_PRESET_XINPUT||preset>GAME_PRESET_ARROWS){errno=EINVAL;return -1;}
 memset(p->buttons,0,sizeof(p->buttons));memset(p->stick_keys,0,sizeof(p->stick_keys));
 p->preset=(uint8_t)preset;
 if(preset==GAME_PRESET_XINPUT){p->input_mode=GAME_INPUT_XINPUT;p->mouse_stick=GAME_MOUSE_NONE;return 0;}
 p->input_mode=GAME_INPUT_KEYBOARD_MOUSE;p->mouse_stick=GAME_MOUSE_RIGHT_STICK;
 uint16_t *b=p->buttons,*s=p->stick_keys;
 b[GAME_BUTTON_L2]=GAME_BIND_MOUSE_RIGHT;b[GAME_BUTTON_R2]=GAME_BIND_MOUSE_LEFT;b[GAME_BUTTON_R3]=GAME_BIND_MOUSE_MIDDLE;
 b[GAME_BUTTON_OPTIONS]=0x1B;b[GAME_BUTTON_CREATE]=0x09;
 if(preset==GAME_PRESET_WASD_MOUSE){
  s[GAME_STICK_LEFT_UP]='W';s[GAME_STICK_LEFT_DOWN]='S';s[GAME_STICK_LEFT_LEFT]='A';s[GAME_STICK_LEFT_RIGHT]='D';
  b[GAME_BUTTON_CROSS]=0x20;b[GAME_BUTTON_CIRCLE]='C';b[GAME_BUTTON_SQUARE]='R';b[GAME_BUTTON_TRIANGLE]='E';
  b[GAME_BUTTON_L1]='Q';b[GAME_BUTTON_R1]='F';b[GAME_BUTTON_L3]=0x10;
  b[GAME_BUTTON_UP]='1';b[GAME_BUTTON_DOWN]='2';b[GAME_BUTTON_LEFT]='3';b[GAME_BUTTON_RIGHT]='4';b[GAME_BUTTON_TOUCHPAD]='M';
 }else{
  s[GAME_STICK_LEFT_UP]=0x26;s[GAME_STICK_LEFT_DOWN]=0x28;s[GAME_STICK_LEFT_LEFT]=0x25;s[GAME_STICK_LEFT_RIGHT]=0x27;
  b[GAME_BUTTON_UP]=0x26;b[GAME_BUTTON_DOWN]=0x28;b[GAME_BUTTON_LEFT]=0x25;b[GAME_BUTTON_RIGHT]=0x27;
  b[GAME_BUTTON_CROSS]=0x0D;b[GAME_BUTTON_CIRCLE]=0x1B;b[GAME_BUTTON_SQUARE]=0x20;b[GAME_BUTTON_TRIANGLE]=0x08;
  b[GAME_BUTTON_L1]=0x21;b[GAME_BUTTON_R1]=0x22;
 }
 return 0;
}
int game_profile_preset_for_imports(uint32_t f){
 const uint32_t modern=PE_IMPORT_D3D9|PE_IMPORT_D3D10|PE_IMPORT_D3D11|PE_IMPORT_D3D12|PE_IMPORT_DXGI|PE_IMPORT_VULKAN;
 const uint32_t graphics=modern|PE_IMPORT_D3D8|PE_IMPORT_DDRAW|PE_IMPORT_OPENGL;
 /* XInput (or .NET, which loads everything dynamically) and any Direct3D 9+ / Vulkan game keep the pad. */
 if(f&(PE_IMPORT_XINPUT|PE_IMPORT_MSCOREE|modern))return GAME_PRESET_XINPUT;
 if(f&(PE_IMPORT_DDRAW|PE_IMPORT_D3D8))return GAME_PRESET_ARROWS;
 return (f&PE_IMPORT_DINPUT)&&!(f&graphics)?GAME_PRESET_ARROWS:GAME_PRESET_XINPUT;
}
int game_profile_default_preset(const GameProfile *p){
 return p&&p->detected_valid&&p->detected.executable[0]?game_profile_preset_for_imports(p->detected.import_flags):GAME_PRESET_XINPUT;
}
void game_profile_init(GameProfile *p,uint32_t appid){
 if(!p)return;memset(p,0,sizeof(*p));p->appid=appid;p->graphics=GAME_GRAPHICS_AUTO;
 p->deadzone=GAME_DEADZONE_DEFAULT;p->rumble=GAME_RUMBLE_DEFAULT;p->mouse_speed=GAME_MOUSE_SPEED_DEFAULT;
 (void)game_profile_apply_preset(p,GAME_PRESET_XINPUT);
}
void game_profile_mark_played(GameProfile *p,uint64_t utc){if(p&&utc)p->last_played=utc;}

static int utf8_text(const char *s,size_t capacity,int control_ok){
 size_t n=strnlen(s,capacity);if(n>=capacity)return 0;
 for(size_t i=0;i<n;){
  unsigned char c=(unsigned char)s[i];
  if(c<0x80){if(!control_ok&&(c<0x20||c==0x7f))return 0;++i;continue;}
  size_t k;uint32_t cp;
  if(c>=0xC2&&c<=0xDF){k=1;cp=c&0x1Fu;}
  else if(c>=0xE0&&c<=0xEF){k=2;cp=c&0x0Fu;}
  else if(c>=0xF0&&c<=0xF4){k=3;cp=c&0x07u;}
  else return 0;
  if(k>n-i-1)return 0;
  for(size_t j=1;j<=k;++j){unsigned char x=(unsigned char)s[i+j];if((x&0xC0)!=0x80)return 0;cp=cp<<6|(x&0x3Fu);}
  if((k==2&&cp<0x800)||(k==3&&(cp<0x10000||cp>0x10FFFF))||(cp>=0xD800&&cp<=0xDFFF))return 0;
  i+=k+1;
 }
 return 1;
}
static int path_ok(const char *s,size_t capacity,int exe){
 if(!utf8_text(s,capacity,0))return 0;
 char norm[GAME_PROFILE_PATH];if(pe_normalize_path(s,norm,sizeof(norm))||strcmp(norm,s))return 0;
 size_t n=strlen(s);
 if(exe&&n&&!(n>4&&s[n-4]=='.'&&(s[n-3]|0x20)=='e'&&(s[n-2]|0x20)=='x'&&(s[n-1]|0x20)=='e'))return 0;
 return 1;
}
static int runtime_ok(const GameRuntimeOptions *r){
 unsigned w=r->desktop_width,h=r->desktop_height;
 if((w||h)&&(w<320||w>3840||h<200||h>2160))return 0;
 if(r->scaling>GAME_SCALING_STRETCH||r->view>GAME_VIEW_DESKTOP||r->show_fps>GAME_FPS_EXTENDED||r->cpu>GAME_CPU_TRANSLATOR||r->thread_scheduling>1||
    r->shared_input>1||r->fast_clock>1||r->env_count>GAME_PROFILE_ENV)return 0;
 if(prospero_env_list_check(r->env,r->env_count,r->show_fps,NULL))return 0;
 /* The extended overlay takes one [debug] env line of the runtime's five (DXVK_HUD, refused above while set by hand). */
 if(r->show_fps==GAME_FPS_EXTENDED&&r->env_count>=GAME_PROFILE_ENV)return 0;
 for(unsigned i=r->env_count;i<GAME_PROFILE_ENV;++i)if(r->env[i][0])return 0;
 return 1;
}
int game_profile_runtime_default(const GameRuntimeOptions *r){
 return r&&!r->desktop_width&&!r->desktop_height&&!r->scaling&&!r->view&&!r->show_fps&&!r->cpu&&!r->thread_scheduling&&
  !r->shared_input&&!r->fast_clock&&!r->env_count;
}
static int launch_path_ok(uint32_t appid,const char *path,size_t cap){
 return path_ok(path,cap,1)||(GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL&&path_ok(path,cap,0)&&local_batch_name(path));
}
static int detected_ok(uint32_t appid,const GameProfileDetected *d){
 return d->arch<=64&&(d->arch==0||d->arch==32||d->arch==64)&&d->graphics<=GAME_GRAPHICS_D3D12&&d->drm<=GAME_DRM_UNSUPPORTED&&
  d->compat<=GAME_COMPAT_UNSUPPORTED&&d->reason<=GAME_REASON_USER&&d->steamstub_variant<=STEAMSTUB_UNKNOWN&&d->confidence<=2&&
  d->role<=PE_ROLE_TOOL&&launch_path_ok(appid,d->executable,sizeof(d->executable))&&utf8_text(d->arguments,sizeof(d->arguments),0)&&
  path_ok(d->working_dir,sizeof(d->working_dir),0)&&utf8_text(d->note,sizeof(d->note),0)&&note_valid(&d->note_code);
}
int game_profile_validate(const GameProfile *p){
 if(!p||!p->appid||(p->overrides&~GAME_OVERRIDE_ALL)||(p->arch!=0&&p->arch!=32&&p->arch!=64)||p->graphics>GAME_GRAPHICS_2D||p->children>GAME_CHILDREN_ON||
    (p->dxvk!=GAME_DXVK_DEFAULT&&p->dxvk!=GAME_DXVK_3)||p->d3dx>GAME_D3DX_OFF||p->fps_limit>=GAME_FPS_LIMIT_COUNT||p->sud>GAME_SUD_ON||p->cpu_cores>=GAME_CPU_CORES_COUNT||
    p->input_mode>GAME_INPUT_PLAYSTATION||p->pad_switch>1||p->windows_language>=GAME_WINDOWS_LANGUAGES||p->players>GAME_PLAYERS_MAX||p->audio>GAME_AUDIO_71||p->refresh>GAME_REFRESH_OFF||
    p->overlay>GAME_OVERLAY_OFF||p->guard>GAME_GUARD_OFF||p->no_frame>GAME_NO_FRAME_OFF||p->preset>GAME_PRESET_ARROWS||p->mouse_stick>GAME_MOUSE_RIGHT_STICK||p->deadzone>GAME_DEADZONE_MAX||
    p->trigger_deadzone>GAME_DEADZONE_MAX||p->rumble>100||
    p->favorite>1||p->ddraw>GAME_DDRAW_WINE||p->cloud_off>1||p->cloud_on>1||(p->cloud_on&&p->cloud_off)||p->steam_mode>GAME_STEAM_CLIENT||p->wine_debug>GAME_WINE_DEBUG_VERBOSE||p->language>=GAME_LANGUAGE_CHOICES||
    p->trigger_rumble>GAME_TRIGGER_EFFECT_MAX||p->trigger_resistance>GAME_TRIGGER_EFFECT_MAX||p->light_bar>=GAME_LIGHT_COUNT||p->input_switch>1||
    p->switch_preset>GAME_SWITCH_PRESET_WASD||p->compat>GAME_COMPAT_UNSUPPORTED||p->reason>GAME_REASON_USER||p->drm>GAME_DRM_UNSUPPORTED||p->detected_valid>1||
    !p->mouse_speed||p->mouse_speed>20000)goto bad;
 for(int i=0;i<GAME_PROFILE_BUTTONS;++i)if(!binding_valid(p->buttons[i]))goto bad;
 for(int i=0;i<GAME_PROFILE_STICK_KEYS;++i)if(!binding_valid(p->stick_keys[i]))goto bad;
 if(!launch_path_ok(p->appid,p->executable,sizeof(p->executable))||!path_ok(p->working_dir,sizeof(p->working_dir),0)||
    !path_ok(p->unwrapped,sizeof(p->unwrapped),1)||!utf8_text(p->arguments,sizeof(p->arguments),0)||
    !utf8_text(p->compat_note,sizeof(p->compat_note),0)||!note_valid(&p->compat_code)||!detected_ok(p->appid,&p->detected)||!runtime_ok(&p->runtime))goto bad;
 if(!memchr(p->wine_channels,0,sizeof(p->wine_channels))||(p->wine_channels[0]&&!prospero_winedebug_check(p->wine_channels)))goto bad;
 return 0;
bad:errno=EINVAL;return -1;
}

static void copy_text(char *out,size_t capacity,const char *in){
 size_t n=in?strnlen(in,capacity-1):0;memcpy(out,in?in:"",n);out[n]=0;
}
int game_profile_apply_detection(GameProfile *p,const GameDetection *d){
 if(!p||!d){errno=EINVAL;return -1;}
 GameProfileDetected x;memset(&x,0,sizeof(x));
 if(d->launch){
  if(launch_path_ok(p->appid,d->launch->executable,sizeof(d->launch->executable)))copy_text(x.executable,sizeof(x.executable),d->launch->executable);
  if(utf8_text(d->launch->arguments,sizeof(d->launch->arguments),0))copy_text(x.arguments,sizeof(x.arguments),d->launch->arguments);
  if(path_ok(d->launch->working_dir,sizeof(d->launch->working_dir),0))copy_text(x.working_dir,sizeof(x.working_dir),d->launch->working_dir);
  x.confidence=d->launch->confidence<=2?d->launch->confidence:0;x.role=d->launch->role<=PE_ROLE_TOOL?d->launch->role:PE_ROLE_TOOL;
 }
 if(d->image){x.arch=d->image->arch;x.graphics=(uint8_t)pe_recommend_graphics(d->image);x.import_flags=d->image->import_flags;}
 int stub=d->stub&&d->stub->variant>STEAMSTUB_NONE&&d->stub->variant<=STEAMSTUB_UNKNOWN;
 int unwrapped=stub&&d->unwrapped&&d->unwrapped[0]&&path_ok(d->unwrapped,GAME_PROFILE_PATH,1);
 if(stub){x.steamstub_variant=d->stub->variant;x.steamstub_app_id=d->stub->app_id;}
 int anticheat=x.role==PE_ROLE_ANTICHEAT||(x.import_flags&PE_IMPORT_ANTICHEAT);
 int denuvo=!anticheat&&(x.import_flags&PE_HINT_DENUVO);   /* refused as anti-cheat is, with its own note */
 int launcher=x.role==PE_ROLE_THIRD_PARTY||(x.import_flags&PE_IMPORT_UBISOFT);
 if(anticheat||denuvo||launcher)x.drm=GAME_DRM_UNSUPPORTED;
 else if(stub)x.drm=unwrapped?GAME_DRM_STEAMSTUB_UNWRAPPED:GAME_DRM_STEAMSTUB;
 else if(d->steam_api_present||(x.import_flags&(PE_IMPORT_STEAM_API|PE_IMPORT_STEAM_API64)))x.drm=GAME_DRM_STEAMWORKS;
 else if(d->image)x.drm=GAME_DRM_NONE;
 x.compat=GAME_COMPAT_UNSUPPORTED;
 if(!x.executable[0]){x.reason=GAME_REASON_NO_EXECUTABLE;game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_NO_EXECUTABLE,0,0);}
 else if(d->image&&d->image->is_dll){x.reason=GAME_REASON_NO_EXECUTABLE;game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_DLL,0,0);}
 else if(d->image&&!d->image->arch){x.reason=GAME_REASON_ARCHITECTURE;game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_ARCHITECTURE,0,0);}
 else if(anticheat){x.reason=GAME_REASON_ANTICHEAT;game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_ANTICHEAT,0,0);}
 else if(denuvo){x.reason=GAME_REASON_ANTICHEAT;game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_DENUVO,0,0);}
 else if(launcher){x.reason=GAME_REASON_LAUNCHER;game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_LAUNCHER,0,0);}
 else if(stub&&!unwrapped&&!d->stub->unwrap_supported){
  x.reason=GAME_REASON_STEAMSTUB;
  if(d->stub->variant==STEAMSTUB_UNKNOWN)game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_STEAMSTUB_UNKNOWN,0,0);
  else game_note_set(&x.note_code,x.note,sizeof(x.note),d->stub->via_tls?GAME_NOTE_STEAMSTUB_TLS:GAME_NOTE_STEAMSTUB,d->stub->variant,d->stub->arch);
 }else{
  x.compat=GAME_COMPAT_UNKNOWN;
  if(d->image&&d->image->is_dotnet)game_note_set(&x.note_code,x.note,sizeof(x.note),GAME_NOTE_DOTNET,0,0);
 }
 p->detected=x;p->detected_valid=1;p->drm=x.drm;
 if(unwrapped)copy_text(p->unwrapped,sizeof(p->unwrapped),d->unwrapped);else p->unwrapped[0]=0;
 game_profile_reset_overrides(p,0);
 diag_emit(DIAG_PROFILE_STAGE,STAGE_DETECTED,x.compat*16+x.reason);
 return 0;
}
void game_profile_reset_overrides(GameProfile *p,uint32_t bits){
 if(!p)return;p->overrides&=~bits&GAME_OVERRIDE_ALL;
 if(!(p->overrides&GAME_OVERRIDE_EXECUTABLE))p->executable_picked=0;
 if(bits&GAME_OVERRIDE_INPUT){(void)game_profile_apply_preset(p,game_profile_default_preset(p));p->deadzone=GAME_DEADZONE_DEFAULT;p->trigger_deadzone=0;p->rumble=GAME_RUMBLE_DEFAULT;p->mouse_speed=GAME_MOUSE_SPEED_DEFAULT;}
 if(!p->detected_valid)return;
 /* Controls the player never chose follow the detection (keyboard for old games without XInput). */
 if(!(p->overrides&GAME_OVERRIDE_INPUT)){int preset=game_profile_default_preset(p);if(p->preset!=preset)(void)game_profile_apply_preset(p,preset);}
 const GameProfileDetected *x=&p->detected;
 if(!(p->overrides&GAME_OVERRIDE_EXECUTABLE)){copy_text(p->executable,sizeof(p->executable),x->executable);p->arch=x->arch;}
 if(!(p->overrides&GAME_OVERRIDE_ARGUMENTS))copy_text(p->arguments,sizeof(p->arguments),x->arguments);
 /* The Steam working directory belongs to the detected executable; another one runs in its own folder. */
 if(!(p->overrides&GAME_OVERRIDE_WORKING_DIR))
  copy_text(p->working_dir,sizeof(p->working_dir),(p->overrides&GAME_OVERRIDE_EXECUTABLE)&&strcmp(p->executable,x->executable)?"":x->working_dir);
 if(!(p->overrides&GAME_OVERRIDE_GRAPHICS))p->graphics=x->graphics;
 if(!(p->overrides&GAME_OVERRIDE_COMPAT)){p->compat=x->compat;p->reason=x->reason;copy_text(p->compat_note,sizeof(p->compat_note),x->note);p->compat_code=x->note_code;}
}

/* Player's launch choices (profile editor). */
static void follow_executable(GameProfile *p){
 if(p->overrides&GAME_OVERRIDE_WORKING_DIR)return;
 const GameProfileDetected *x=&p->detected;
 int detected=p->detected_valid&&!strcmp(p->executable,x->executable);
 copy_text(p->working_dir,sizeof(p->working_dir),detected?x->working_dir:"");
}
static int tracks_executable_pick(const GameProfile *p){
 if(!(p->overrides&GAME_OVERRIDE_EXECUTABLE)||!p->executable[0]||
    !path_ok(p->executable,sizeof(p->executable),1))return 0;
 int role=pe_classify_path(p->executable);return role==PE_ROLE_TOOL||role==PE_ROLE_ANTICHEAT;
}
int game_profile_set_executable(GameProfile *p,const char *path,uint8_t arch){
 if(!p||(path&&(!path[0]||!launch_path_ok(p->appid,path,GAME_PROFILE_PATH)))||(arch!=0&&arch!=32&&arch!=64)){errno=EINVAL;return -1;}
 if(path){copy_text(p->executable,sizeof(p->executable),path);p->arch=arch;p->overrides|=GAME_OVERRIDE_EXECUTABLE;}
 else{
  p->overrides&=~(uint32_t)GAME_OVERRIDE_EXECUTABLE;
  copy_text(p->executable,sizeof(p->executable),p->detected_valid?p->detected.executable:"");p->arch=p->detected_valid?p->detected.arch:0;
 }
 p->executable_picked=(uint8_t)tracks_executable_pick(p);
 follow_executable(p);return 0;
}
int game_profile_set_arguments(GameProfile *p,const char *a){
 if(!p||(a&&!utf8_text(a,GAME_PROFILE_ARGUMENTS,0))){errno=EINVAL;return -1;}
 if(a){copy_text(p->arguments,sizeof(p->arguments),a);p->overrides|=GAME_OVERRIDE_ARGUMENTS;}
 else{p->overrides&=~(uint32_t)GAME_OVERRIDE_ARGUMENTS;copy_text(p->arguments,sizeof(p->arguments),p->detected_valid?p->detected.arguments:"");}
 return 0;
}
int game_profile_set_working_dir(GameProfile *p,const char *dir){
 if(!p||(dir&&!path_ok(dir,GAME_PROFILE_PATH,0))){errno=EINVAL;return -1;}
 if(dir){copy_text(p->working_dir,sizeof(p->working_dir),dir);p->overrides|=GAME_OVERRIDE_WORKING_DIR;return 0;}
 p->overrides&=~(uint32_t)GAME_OVERRIDE_WORKING_DIR;follow_executable(p);return 0;
}
int game_profile_set_env(GameProfile *p,unsigned slot,const char *entry,int *code){
 if(code)*code=PROSPERO_ENV_OK;
 if(!p||slot>=GAME_PROFILE_ENV||p->runtime.env_count>GAME_PROFILE_ENV){errno=EINVAL;return -1;}
 GameRuntimeOptions r=p->runtime;
 if(!entry||!entry[0]){
  if(slot>=r.env_count)return 0;
  memmove(r.env[slot],r.env[slot+1],sizeof(r.env[0])*(r.env_count-slot-1u));--r.env_count;memset(r.env[r.env_count],0,sizeof(r.env[0]));
 }else{
  if(strlen(entry)>=GAME_PROFILE_ENV_ENTRY){if(code)*code=PROSPERO_ENV_VALUE_CHARS;errno=EINVAL;return -1;}
  unsigned at=slot<r.env_count?slot:r.env_count;
  memset(r.env[at],0,sizeof(r.env[at]));memcpy(r.env[at],entry,strlen(entry));if(at==r.env_count)++r.env_count;
 }
 unsigned bad=0;int rc=prospero_env_list_check(r.env,r.env_count,r.show_fps,&bad);
 if(!rc&&r.show_fps==GAME_FPS_EXTENDED&&r.env_count>=GAME_PROFILE_ENV)rc=PROSPERO_ENV_TOO_MANY;   /* one line is DXVK_HUD's */
 if(rc){if(code)*code=rc;errno=EINVAL;return -1;}
 p->runtime=r;return 0;
}

int game_profile_set_language(GameProfile *p,unsigned choice){
 if(!p||choice>=GAME_LANGUAGE_CHOICES){errno=EINVAL;return -1;}p->language=(uint8_t)choice;return 0;
}

/* Serialisation. */
typedef struct {unsigned char *p;size_t at,capacity;int bad;} Writer;
typedef struct {const unsigned char *p;size_t at,size;int bad;} Reader;
static void put(Writer *w,const void *data,size_t n){if(w->bad||n>w->capacity-w->at){w->bad=1;return;}memcpy(w->p+w->at,data,n);w->at+=n;}
static void put8(Writer *w,unsigned v){unsigned char b=(unsigned char)v;put(w,&b,1);}
static void put16(Writer *w,unsigned v){unsigned char b[2]={(unsigned char)v,(unsigned char)(v>>8)};put(w,b,2);}
static void put32(Writer *w,uint32_t v){unsigned char b[4]={(unsigned char)v,(unsigned char)(v>>8),(unsigned char)(v>>16),(unsigned char)(v>>24)};put(w,b,4);}
static void put64(Writer *w,uint64_t v){put32(w,(uint32_t)v);put32(w,(uint32_t)(v>>32));}
static void putstr(Writer *w,const char *s,size_t capacity){size_t n=strnlen(s,capacity);if(n>=capacity){w->bad=1;return;}put16(w,(unsigned)n);put(w,s,n);}
/* A note: its code as a token, else the text as it is (GAME_NOTE_NONE). */
static void putnote(Writer *w,const char *s,size_t capacity,const GameNote *n){char t[24];if(n->code&&!note_token(n,t,sizeof(t)))putstr(w,t,sizeof(t));else putstr(w,s,capacity);}
static void get(Reader *r,void *out,size_t n){if(r->bad||n>r->size-r->at){r->bad=1;memset(out,0,n);return;}memcpy(out,r->p+r->at,n);r->at+=n;}
static uint16_t get16(Reader *r){unsigned char b[2];get(r,b,2);return (uint16_t)(b[0]|b[1]<<8);}
static uint32_t get32(Reader *r){unsigned char b[4];get(r,b,4);return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static uint64_t get64(Reader *r){uint64_t lo=get32(r);return lo|(uint64_t)get32(r)<<32;}
static void getstr(Reader *r,char *out,size_t capacity){
 size_t n=get16(r);if(r->bad||n>=capacity||n>r->size-r->at){r->bad=1;out[0]=0;return;}
 memcpy(out,r->p+r->at,n);out[n]=0;r->at+=n;if(memchr(out,0,n))r->bad=1;
}
static uint32_t crc_update(uint32_t c,const unsigned char *p,size_t n){
 for(size_t i=0;i<n;++i){c^=p[i];for(int k=0;k<8;++k)c=c&1?(c>>1)^0xEDB88320u:c>>1;}return c;
}
/* CRC-32 (zlib polynomial) of the whole record with the CRC field (bytes 20..23) skipped. */
static uint32_t record_crc(const unsigned char *p,size_t n){return ~crc_update(crc_update(0xFFFFFFFFu,p,20),p+24,n-24);}
static uint32_t le32(const unsigned char *b){return (uint32_t)b[0]|(uint32_t)b[1]<<8|(uint32_t)b[2]<<16|(uint32_t)b[3]<<24;}
static void store32(unsigned char *b,uint32_t v){b[0]=(unsigned char)v;b[1]=(unsigned char)(v>>8);b[2]=(unsigned char)(v>>16);b[3]=(unsigned char)(v>>24);}

int game_profile_encode(const GameProfile *p,unsigned char *out,size_t capacity,size_t *size){
 if(!out||!size||game_profile_validate(p)){errno=EINVAL;return -1;}
 Writer w={out,0,capacity,0};
 /* Lowest version that holds the profile: older builds keep reading records without a DirectDraw choice. switch_preset
  * needs v9 since the in-game switch is always on (2026-10-30). */
 int v9=p->trigger_rumble||p->trigger_resistance||p->light_bar||p->input_switch||p->switch_preset||p->runtime.show_fps==GAME_FPS_EXTENDED;
 int v12=p->players>1||p->audio||p->refresh==GAME_REFRESH_120||p->overlay||p->guard||p->no_frame||p->input_mode==GAME_INPUT_PLAYSTATION;
 int v13=p->graphics>GAME_GRAPHICS_D3D12||p->children;
 uint32_t version=p->d3dx?15u:p->dxvk?14u:v13?13u:v12?12u:game_profile_mouse_wheel_bindings(p)?11u:p->wine_channels[0]?10u:v9?9u:p->language?8u:p->deadzone||p->trigger_deadzone||p->rumble!=GAME_RUMBLE_DEFAULT?7u:p->wine_debug?6u:p->steam_mode?5u:p->cloud_off?4u:!game_profile_runtime_default(&p->runtime)?3u:p->ddraw?2u:1u;
 put(&w,MAGIC,8);put32(&w,version);put32(&w,0);put32(&w,p->appid);put32(&w,0);
 put32(&w,p->overrides);
 unsigned char bytes[11]={p->arch,p->graphics,p->input_mode,p->preset,p->mouse_stick,p->deadzone,p->favorite,p->compat,p->reason,p->drm,p->detected_valid};
 put(&w,bytes,sizeof(bytes));put8(&w,p->ddraw);put16(&w,p->mouse_speed);
 for(int i=0;i<GAME_PROFILE_BUTTONS;++i)put16(&w,p->buttons[i]);
 for(int i=0;i<GAME_PROFILE_STICK_KEYS;++i)put16(&w,p->stick_keys[i]);
 put64(&w,p->last_played);
 putstr(&w,p->executable,sizeof(p->executable));putstr(&w,p->arguments,sizeof(p->arguments));putstr(&w,p->working_dir,sizeof(p->working_dir));
 putstr(&w,p->unwrapped,sizeof(p->unwrapped));putnote(&w,p->compat_note,sizeof(p->compat_note),&p->compat_code);
 const GameProfileDetected *x=&p->detected;
 unsigned char detected[8]={x->arch,x->graphics,x->drm,x->compat,x->reason,x->steamstub_variant,x->confidence,x->role};
 put(&w,detected,sizeof(detected));put32(&w,x->import_flags);put32(&w,x->steamstub_app_id);
 putstr(&w,x->executable,sizeof(x->executable));putstr(&w,x->arguments,sizeof(x->arguments));
 putstr(&w,x->working_dir,sizeof(x->working_dir));putnote(&w,x->note,sizeof(x->note),&x->note_code);
 if(version>=3){
  const GameRuntimeOptions *r=&p->runtime;
  put16(&w,r->desktop_width);put16(&w,r->desktop_height);
  unsigned char opts[8]={r->scaling,r->view,r->show_fps,r->cpu,r->thread_scheduling,r->shared_input,r->fast_clock,r->env_count};
  put(&w,opts,sizeof(opts));
  for(unsigned i=0;i<r->env_count&&i<GAME_PROFILE_ENV;++i)putstr(&w,r->env[i],sizeof(r->env[i]));
 }
 if(version>=4)put8(&w,p->cloud_off);
 if(version>=5)put8(&w,p->steam_mode);
 if(version>=6)put8(&w,p->wine_debug);
 if(version>=7){put8(&w,p->trigger_deadzone);put8(&w,p->rumble);}
 if(version>=8)put8(&w,p->language);
 if(version>=9){unsigned char ds[5]={p->trigger_rumble,p->trigger_resistance,p->light_bar,p->input_switch,p->switch_preset};put(&w,ds,sizeof(ds));}
 if(version>=10)putstr(&w,p->wine_channels,sizeof(p->wine_channels));
 if(version>=12){unsigned char x12[6]={p->players,p->audio,p->refresh==GAME_REFRESH_120?GAME_REFRESH_120:GAME_REFRESH_DEFAULT,p->overlay,p->guard,p->no_frame};   /* OFF: the sidecar */
  put(&w,x12,sizeof(x12));}
 if(version>=13)put8(&w,p->children);
 if(version>=14)put8(&w,p->dxvk);
 if(version>=15)put8(&w,p->d3dx);
 if(w.bad||w.at>GAME_PROFILE_RECORD_MAX){errno=ENOSPC;return -1;}
 store32(out+12,(uint32_t)w.at);store32(out+20,record_crc(out,w.at));*size=w.at;return 0;
}
int game_profile_decode(const unsigned char *data,size_t size,GameProfile *p){
 if(!data||!p){errno=EINVAL;return -1;}
 if(size<24||memcmp(data,MAGIC,8)){errno=EINVAL;return -1;}
 uint32_t version=le32(data+8);
 if(version>GAME_PROFILE_VERSION){errno=ENOTSUP;return -1;}
 if(version<1||le32(data+12)!=size||size>GAME_PROFILE_RECORD_MAX||le32(data+20)!=record_crc(data,size)){errno=EINVAL;return -1;}
 GameProfile q;memset(&q,0,sizeof(q));Reader r={data,16,size,0};
 q.appid=get32(&r);(void)get32(&r);q.overrides=get32(&r);
 unsigned char bytes[12];get(&r,bytes,sizeof(bytes));
 q.arch=bytes[0];q.graphics=bytes[1];q.input_mode=bytes[2];q.preset=bytes[3];q.mouse_stick=bytes[4];q.deadzone=bytes[5];
 q.favorite=bytes[6];q.compat=bytes[7];q.reason=bytes[8];q.drm=bytes[9];q.detected_valid=bytes[10];
 if(version==1&&bytes[11])r.bad=1;else q.ddraw=bytes[11];   /* v1: padding; v2: ddraw (validated below) */
 q.mouse_speed=get16(&r);
 for(int i=0;i<GAME_PROFILE_BUTTONS;++i)q.buttons[i]=get16(&r);
 for(int i=0;i<GAME_PROFILE_STICK_KEYS;++i)q.stick_keys[i]=get16(&r);
 q.last_played=get64(&r);
 getstr(&r,q.executable,sizeof(q.executable));getstr(&r,q.arguments,sizeof(q.arguments));getstr(&r,q.working_dir,sizeof(q.working_dir));
 getstr(&r,q.unwrapped,sizeof(q.unwrapped));getstr(&r,q.compat_note,sizeof(q.compat_note));
 GameProfileDetected *x=&q.detected;unsigned char detected[8];get(&r,detected,sizeof(detected));
 x->arch=detected[0];x->graphics=detected[1];x->drm=detected[2];x->compat=detected[3];x->reason=detected[4];
 x->steamstub_variant=detected[5];x->confidence=detected[6];x->role=detected[7];
 x->import_flags=get32(&r);x->steamstub_app_id=get32(&r);
 getstr(&r,x->executable,sizeof(x->executable));getstr(&r,x->arguments,sizeof(x->arguments));
 getstr(&r,x->working_dir,sizeof(x->working_dir));getstr(&r,x->note,sizeof(x->note));
 if(!r.bad){note_read(q.compat_note,sizeof(q.compat_note),&q.compat_code);note_read(x->note,sizeof(x->note),&x->note_code);}
 if(version>=3){
  GameRuntimeOptions *o=&q.runtime;unsigned char opts[8];
  o->desktop_width=get16(&r);o->desktop_height=get16(&r);get(&r,opts,sizeof(opts));
  o->scaling=opts[0];o->view=opts[1];o->show_fps=opts[2];o->cpu=opts[3];o->thread_scheduling=opts[4];o->shared_input=opts[5];
  o->fast_clock=opts[6];o->env_count=opts[7];
  if(o->env_count>GAME_PROFILE_ENV)r.bad=1;
  for(unsigned i=0;!r.bad&&i<o->env_count;++i){getstr(&r,o->env[i],sizeof(o->env[i]));if(!o->env[i][0])r.bad=1;}
 }
 if(version>=4){unsigned char off=0;get(&r,&off,1);q.cloud_off=off;}
 if(version>=5){unsigned char mode=0;get(&r,&mode,1);q.steam_mode=mode;}
 if(version>=6){unsigned char level=0;get(&r,&level,1);q.wine_debug=level;}
 if(version>=7){unsigned char t[2]={0,0};get(&r,t,2);q.trigger_deadzone=t[0];q.rumble=t[1];}
 else if(q.deadzone>90)r.bad=1;   /* the v1-v6 range */
 else{q.rumble=GAME_RUMBLE_DEFAULT;q.deadzone=q.deadzone==20u?0u:q.deadzone>GAME_DEADZONE_MAX?(uint8_t)GAME_DEADZONE_MAX:q.deadzone;}
 if(version>=8){unsigned char l=0;get(&r,&l,1);q.language=l;}
 if(version>=9){unsigned char ds[5]={0};get(&r,ds,sizeof(ds));q.trigger_rumble=ds[0];q.trigger_resistance=ds[1];q.light_bar=ds[2];q.input_switch=ds[3];q.switch_preset=ds[4];}
 else if(q.runtime.show_fps>GAME_FPS_ON)r.bad=1;   /* the extended overlay exists from v9 */
 if(version>=10){getstr(&r,q.wine_channels,sizeof(q.wine_channels));if(version==10&&!q.wine_channels[0])r.bad=1;}   /* v10: written only when set */
 if(version<11&&game_profile_mouse_wheel_bindings(&q))r.bad=1;   /* the runtime .6 mouse bindings exist from v11 */
 if(version>=12){unsigned char x12[6]={0};get(&r,x12,sizeof(x12));q.players=x12[0];q.audio=x12[1];q.refresh=x12[2];q.overlay=x12[3];q.guard=x12[4];q.no_frame=x12[5];
  if(q.refresh>GAME_REFRESH_120)r.bad=1;}   /* 1.4.4: the wire value stays 0/1 (OFF = 2 lives in memory and in "<stem>.y.bin" only) */
 else if(q.input_mode==GAME_INPUT_PLAYSTATION)r.bad=1;           /* the PlayStation mode exists from v12 */
 if(version>=13){unsigned char c=0;get(&r,&c,1);q.children=c;}
 else if(q.graphics>GAME_GRAPHICS_D3D12)r.bad=1;                 /* WineD3D on Vulkan and 2D only exist from v13 */
 if(version>=14){unsigned char d=0;get(&r,&d,1);q.dxvk=d;if(version==14&&!d)r.bad=1;}   /* v14: written only when set */
 if(version>=15){unsigned char d=0;get(&r,&d,1);q.d3dx=d;if(version==15&&!d)r.bad=1;}   /* v15: likewise */
 if(r.bad||r.at!=size||game_profile_validate(&q)){memset(&q,0,sizeof(q));errno=EINVAL;return -1;}
 *p=q;return 0;
}

static int record_name(uint32_t appid,char out[32]){char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}snprintf(out,32,"%s.bin",stem);return 0;}
/* Keep explicitly selected tools identifiable across launches while older apps can still read the profile.
 * The second path protects the old choice if its replacement fails to save. */
static int executable_pick_name(uint32_t appid,char out[32]){
 char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0)return -1;
 snprintf(out,32,"%s.exe.bin",stem);return 0;
}
static int executable_pick_matches(const char *data,size_t size,const char *exe){
 size_t n=strlen(exe);
 for(size_t at=0;at<size;){
  const char *end=memchr(data+at,'\n',size-at);if(!end)break;
  size_t len=(size_t)(end-(data+at));if(len==n&&!memcmp(data+at,exe,n))return 1;
  at+=len+1;
 }
 return 0;
}
static int executable_pick_save(PrivateStore *s,const char *name,const GameProfile *p,const unsigned char *old,size_t old_size){
 char paths[2*GAME_PROFILE_PATH];size_t size=0;
 int rc=private_store_read(s,name,paths,sizeof(paths),&size);
 if(rc<0)return -1;
 if(!rc&&executable_pick_matches(paths,size,p->executable))return 0;
 GameProfile previous;
 int keep=!rc&&old_size&&!game_profile_decode(old,old_size,&previous)&&
     executable_pick_matches(paths,size,previous.executable);
 int n=snprintf(paths,sizeof(paths),"%s\n%s%s",p->executable,keep?previous.executable:"",keep?"\n":"");
 if(n<0||(size_t)n>=sizeof(paths)){errno=EINVAL;return -1;}
 return private_store_write(s,name,paths,(size_t)n);
}
/* Sidecar "<stem>.x.bin" (runtime .37, docs/PERF_OVERLAY.md, docs/GAME_PROFILES.md), the settings a record the previous app
 * still reads cannot hold. Version 4 (1.4.3, the only version written):
 * "PS5GPRX\0" @0, u32 version 4 @8, u32 size of the whole file @12 (56 + the paths), u32 appid @16, u32 CRC-32 of bytes 0..19
 * and 24..size @20, u32 the CRC of the record it goes with @24 (that record's bytes 20..23), u8 fps_limit @28
 * (GAME_FPS_LIMIT_*, GLOBAL allowed), u8 flags @29: bit 0 SIDECAR_EXE (a local game's executable is a Windows batch file),
 * bit 1 SIDECAR_DETECTED (the detected executable is one), bit 2 SIDECAR_EXE_CHOSEN (only with bit 0: that executable is the
 * player's choice, GAME_OVERRIDE_EXECUTABLE), bit 3 SIDECAR_CLOUD_ON (cloud saves "Włączona" for this game, never with the
 * record's cloud_off), other bits 0; 2 zero bytes; then the identity of that record's file as written (private_store_identity):
 * u64 inode @32, i64 mtime seconds @40, u32 mtime nanoseconds @48, u32 size @52; then per set path bit, in bit order (EXE,
 * DETECTED), u16 length (1..GAME_PROFILE_PATH-1) + the path bytes (no NUL). A sidecar holds at least one setting: fps_limit not
 * GLOBAL or a flag. Older 1.4.3 test builds wrote, and this reads too: version 2 (56 B, flags byte 0, or 0/1 = cloud_on in the
 * first UX build) and version 3 (the batch build: flags = batch bits 0..2 only, at least one path). Version 1 (32 B, CRC only,
 * never released) and anything newer read as foreign.
 * It counts only beside the very record file it was written with: every save replaces the record (a new file by rename: a new
 * inode while the old one still exists, a later time), so a record an older app saved since - also after deleting the
 * profile and recreating an identical one, same bytes and CRC - leaves it unused (the settings are those of the app that saved
 * last). An older app can only write after a rollback (an app restart), so its time is later even at 1 s granularity, and an
 * inode reused by then still differs in time. Absent, foreign, newer or corrupt reads as the defaults, never as an error;
 * written with the record when one of its settings is set, removed when none is. An older app never opens it. A copy of the
 * profiles (new inodes) drops the binding too: the settings read as their defaults then. */
enum{SIDECAR_SIZE=56,SIDECAR_V2=2,SIDECAR_V3=3,SIDECAR_VERSION=4,SIDECAR_MAX=SIDECAR_SIZE+2*(2+GAME_PROFILE_PATH)};
enum{SIDECAR_EXE=1u,SIDECAR_DETECTED=2u,SIDECAR_EXE_CHOSEN=4u,SIDECAR_CLOUD_ON=8u,SIDECAR_BATCH_BITS=7u,SIDECAR_FLAGS=15u};
static const unsigned char SIDECAR_MAGIC[8]={'P','S','5','G','P','R','X',0};
static int sidecar_name(uint32_t appid,char out[32]){char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}snprintf(out,32,"%s.x.bin",stem);return 0;}
static int is_batch(uint32_t appid,const char *path){return GAME_ID_PROVIDER(appid)==PROVIDER_LOCAL&&path[0]&&!path_ok(path,GAME_PROFILE_PATH,1)&&local_batch_name(path);}
static unsigned sidecar_batch(const GameProfile *p){
 unsigned exe=is_batch(p->appid,p->executable)?SIDECAR_EXE|(p->overrides&GAME_OVERRIDE_EXECUTABLE?SIDECAR_EXE_CHOSEN:0u):0u;
 return exe|(is_batch(p->appid,p->detected.executable)?SIDECAR_DETECTED:0u);
}
static unsigned sidecar_flags(const GameProfile *p){return sidecar_batch(p)|(p->cloud_on?SIDECAR_CLOUD_ON:0u);}
static int sidecar_wanted(const GameProfile *p){return p->fps_limit!=GAME_FPS_LIMIT_GLOBAL||sidecar_flags(p);}
/* The record 1.4.2 still reads: batch paths left out (the executable override off with its path), see the record comment. */
static void record_compat(const GameProfile *p,GameProfile *q){
 *q=*p;unsigned b=sidecar_batch(p);
 if(b&SIDECAR_EXE){q->executable[0]=0;q->overrides&=~(uint32_t)GAME_OVERRIDE_EXECUTABLE;}
 if(b&SIDECAR_DETECTED)q->detected.executable[0]=0;
}
static void sidecar_bind(const PrivateStoreIdentity *id,unsigned char out[24]){
 store32(out,(uint32_t)id->inode);store32(out+4,(uint32_t)(id->inode>>32));store32(out+8,(uint32_t)(uint64_t)id->mtime_s);
 store32(out+12,(uint32_t)((uint64_t)id->mtime_s>>32));store32(out+16,id->mtime_ns);store32(out+20,id->size>UINT32_MAX?UINT32_MAX:(uint32_t)id->size);
}
static size_t sidecar_path(unsigned char *out,const char *path){
 size_t n=strnlen(path,GAME_PROFILE_PATH-1);out[0]=(unsigned char)n;out[1]=(unsigned char)(n>>8);memcpy(out+2,path,n);return 2+n;
}
static size_t sidecar_encode(const GameProfile *p,uint32_t record_crc_value,const PrivateStoreIdentity *id,unsigned char out[SIDECAR_MAX]){
 unsigned f=sidecar_flags(p);size_t n=SIDECAR_SIZE;
 memset(out,0,SIDECAR_MAX);memcpy(out,SIDECAR_MAGIC,8);store32(out+8,SIDECAR_VERSION);store32(out+16,p->appid);
 store32(out+24,record_crc_value);out[28]=p->fps_limit;out[29]=(unsigned char)f;sidecar_bind(id,out+32);
 if(f&SIDECAR_EXE)n+=sidecar_path(out+n,p->executable);
 if(f&SIDECAR_DETECTED)n+=sidecar_path(out+n,p->detected.executable);
 store32(out+12,(uint32_t)n);store32(out+20,record_crc(out,n));return n;
}
static int sidecar_take(const unsigned char *d,size_t size,size_t *at,char *out){
 if(size-*at<2)return -1;size_t n=(size_t)d[*at]|(size_t)d[*at+1]<<8;*at+=2;
 if(!n||n>=GAME_PROFILE_PATH||size-*at<n||memchr(d+*at,0,n))return -1;
 memcpy(out,d+*at,n);out[n]=0;*at+=n;return 0;
}
/* The flags byte of a sidecar of the given version, or -1 when that version cannot hold it. */
static int sidecar_version_flags(uint32_t version,size_t size,unsigned f){
 if(version==SIDECAR_V2)return size==SIDECAR_SIZE&&f<=1u?(int)(f?SIDECAR_CLOUD_ON:0u):-1;   /* 1 = the first UX build's cloud_on */
 if(version==SIDECAR_V3)return f&(SIDECAR_EXE|SIDECAR_DETECTED)&&!(f&~SIDECAR_BATCH_BITS)?(int)f:-1;
 if(version==SIDECAR_VERSION)return f&~SIDECAR_FLAGS?-1:(int)f;
 return -1;
}
/* 1 applied to p, 0 not (another record's or record file's, foreign, corrupt): p is untouched then. */
static int sidecar_apply(const unsigned char *d,size_t size,uint32_t record_crc_value,const PrivateStoreIdentity *id,GameProfile *p){
 unsigned char bound[24];sidecar_bind(id,bound);
 if(size<SIDECAR_SIZE||size>SIDECAR_MAX||memcmp(d,SIDECAR_MAGIC,8))return 0;
 int fv=sidecar_version_flags(le32(d+8),size,d[29]);if(fv<0)return 0;unsigned f=(unsigned)fv;
 if((f&(SIDECAR_EXE|SIDECAR_EXE_CHOSEN))==SIDECAR_EXE_CHOSEN||le32(d+12)!=size||le32(d+16)!=p->appid||
    le32(d+20)!=record_crc(d,size)||le32(d+24)!=record_crc_value||d[30]||d[31]||memcmp(d+32,bound,sizeof(bound)))return 0;
 GameProfile q=*p;q.fps_limit=d[28];q.cloud_on=f&SIDECAR_CLOUD_ON?1:0;size_t at=SIDECAR_SIZE;
 if((f&SIDECAR_EXE)&&(sidecar_take(d,size,&at,q.executable)||p->executable[0]||(p->overrides&GAME_OVERRIDE_EXECUTABLE)))return 0;   /* the record left it out */
 if((f&SIDECAR_DETECTED)&&(sidecar_take(d,size,&at,q.detected.executable)||p->detected.executable[0]))return 0;
 if(f&SIDECAR_EXE_CHOSEN)q.overrides|=GAME_OVERRIDE_EXECUTABLE;
 if(at!=size||(q.fps_limit==GAME_FPS_LIMIT_GLOBAL&&!f)||sidecar_flags(&q)!=f||game_profile_validate(&q))return 0;
 *p=q;return 1;
}
/* "<stem>.y.bin" (1.4.4, docs/GAME_PROFILES.md "Wyjście 120 Hz"): the game's own "Wyjście 120 Hz: Wyłączone" (GAME_REFRESH_OFF), which
 * neither the record (0/1 on the wire, older apps refuse more) nor the version 4 sidecar (1.4.3 refuses unknown flags) can hold
 * without an older app losing data; 1.4.3 and older never open this file, so a rollback keeps every setting they know and plays
 * the game at 60 Hz. Little endian, "PS5GPRY\0" @0, u32 version @8, u32 size @12, u32 appid @16, u32 CRC-32 of bytes 0..19 and
 * 24..end @20, u32 the CRC of the record it goes with @24, u8 GAME_REFRESH_OFF @28, then:
 * - version 1 (56 B, final): zero @29..31, the identity of that record's file @32..55 (as the sidecar). Counts only beside that very
 *   record file holding refresh 0; anything else (absent, foreign, another record - an older app saved since, even byte for byte)
 *   reads as Domyślne.
 * - version 2 (64 B, pending, 1.4.5 - closes the crash window of 1.4.4): written BEFORE the record it names. @24 = the CRC of the
 *   record about to be written; @29 bit 0 = the record being replaced was Wyłączone; zero @30..31; @32..55 the identity of the record
 *   file being replaced (zero: none), @56 its CRC, zero @60..63. Counts (a) beside that very replaced file (the record was never
 *   published): its old state, bit 0; (b) beside a record file with the new CRC whose time is within REFRESH_PENDING_S after this
 *   file's own (published right after it, then the save stopped before the final file): Wyłączone. An older app saving the
 *   record later (even byte for byte) is outside that window: Domyślne. 1.4.4 reads version 2 as foreign: Domyślne.
 * A save of Wyłączone: pending, record, final (version 1), sidecar - a crash or failure at any step leaves the old or the new state;
 * a failed pending write fails the save before the record (nothing changed), a failed final write keeps the pending file (still
 * Wyłączone, profile.stage 10). Another choice: the record, then the file's removal (a failed removal does not fail the save). */
enum{REFRESH_FILE_SIZE=56,REFRESH_PENDING_SIZE=64,REFRESH_FILE_MAX=64,REFRESH_PENDING_S=10,STAGE_REFRESH_KEPT=9,STAGE_REFRESH_PENDING=10};
/* profile.stage 9: a stale "<stem>.y.bin" could not be removed (it stays unused); 10: its final write failed, the pending file stays (Wyłączone) */
static const unsigned char REFRESH_MAGIC[8]={'P','S','5','G','P','R','Y',0};
static int refresh_name(uint32_t appid,char out[32]){char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}snprintf(out,32,"%s.y.bin",stem);return 0;}
static void refresh_encode(uint32_t appid,uint32_t record_crc_value,const PrivateStoreIdentity *id,unsigned char out[REFRESH_FILE_SIZE]){
 memset(out,0,REFRESH_FILE_SIZE);memcpy(out,REFRESH_MAGIC,8);store32(out+8,1);store32(out+12,REFRESH_FILE_SIZE);store32(out+16,appid);
 store32(out+24,record_crc_value);out[28]=GAME_REFRESH_OFF;sidecar_bind(id,out+32);store32(out+20,record_crc(out,REFRESH_FILE_SIZE));
}
/* old: the record file being replaced (NULL: none), its CRC and whether it was Wyłączone */
static void refresh_encode_pending(uint32_t appid,uint32_t new_crc,const PrivateStoreIdentity *old,uint32_t old_crc,int old_off,unsigned char out[REFRESH_PENDING_SIZE]){
 memset(out,0,REFRESH_PENDING_SIZE);memcpy(out,REFRESH_MAGIC,8);store32(out+8,2);store32(out+12,REFRESH_PENDING_SIZE);store32(out+16,appid);
 store32(out+24,new_crc);out[28]=GAME_REFRESH_OFF;out[29]=old&&old_off?1:0;if(old){sidecar_bind(old,out+32);store32(out+56,old_crc);}
 store32(out+20,record_crc(out,REFRESH_PENDING_SIZE));
}
static int64_t identity_ns(const PrivateStoreIdentity *id){return id->mtime_s*1000000000+(int64_t)id->mtime_ns;}
/* 1 when "<stem>.y.bin" (d, size; its own file identity self) makes the record (CRC, file identity id, refresh) Wyłączone, 0 not */
static int refresh_off(const unsigned char *d,size_t size,const PrivateStoreIdentity *self,uint32_t appid,uint32_t record_crc_value,const PrivateStoreIdentity *id,unsigned refresh){
 unsigned char bound[24];sidecar_bind(id,bound);
 if(refresh!=GAME_REFRESH_DEFAULT||size<REFRESH_FILE_SIZE||memcmp(d,REFRESH_MAGIC,8)||le32(d+12)!=size||le32(d+16)!=appid||le32(d+20)!=record_crc(d,size)||
    d[28]!=GAME_REFRESH_OFF||d[30]||d[31])return 0;
 if(le32(d+8)==1)return size==REFRESH_FILE_SIZE&&!d[29]&&le32(d+24)==record_crc_value&&!memcmp(d+32,bound,sizeof(bound));
 if(le32(d+8)!=2||size!=REFRESH_PENDING_SIZE||d[29]>1||le32(d+60))return 0;
 if(!memcmp(d+32,bound,sizeof(bound)))return le32(d+56)==record_crc_value&&d[29];   /* (a) the record was never replaced */
 if(le32(d+24)!=record_crc_value||!self)return 0;
 int64_t t=identity_ns(id)-identity_ns(self);   /* (b) published right after this file */
 return t>=-1000000000&&t<=(int64_t)REFRESH_PENDING_S*1000000000;
}
/* The game's current Wyłączone beside the record file `name` (data, size: its bytes): 1 yes, 0 no */
static int refresh_current(PrivateStore *s,const char *name,const char *hz,const unsigned char *data,size_t size,uint32_t appid){
 unsigned char y[REFRESH_FILE_MAX];size_t ys=0;PrivateStoreIdentity id,self;GameProfile q;
 if(size<24||game_profile_decode(data,size,&q)||q.appid!=appid||private_store_read(s,hz,y,sizeof(y),&ys)||private_store_identity(s,name,&id)||private_store_identity(s,hz,&self))return 0;
 return refresh_off(y,ys,&self,appid,le32(data+20),&id,q.refresh);
}
/* "<stem>.d.bin" (1.4.5, docs/DENUVO.md): the game's "Denuvo: bezpośrednie wywołania" and "Rdzenie CPU", which the record and the
 * sidecar cannot hold without an older app refusing them; 1.4.4 and older never open this file (a rollback plays the game with both
 * off, as before). 56 B, little endian, the shape of "<stem>.y.bin": "PS5GPRD\0" @0, u32 version 1 @8, u32 size 56 @12, u32 appid
 * @16, u32 CRC-32 of bytes 0..19 and 24..55 @20, u32 the CRC of the record it goes with @24, u8 sud (GAME_SUD_*) @28, u8 cpu_cores
 * (GAME_CPU_CORES_*) @29, zero @30..31, the identity of that record's file @32..55. Counts only beside that very record file and with
 * at least one of the two set; anything else reads as both off. Written right after the record (before the sidecar), removed when
 * both are off (a failed removal leaves an unused file, profile.stage 10; a failed write fails the save after the sidecar). */
enum{DENUVO_FILE_SIZE=56,STAGE_DENUVO_KEPT=11};
static const unsigned char DENUVO_MAGIC[8]={'P','S','5','G','P','R','D',0};
static int denuvo_name(uint32_t appid,char out[32]){char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}snprintf(out,32,"%s.d.bin",stem);return 0;}
static int denuvo_wanted(const GameProfile *p){return p->sud!=GAME_SUD_OFF||p->cpu_cores!=GAME_CPU_CORES_AUTO;}
static void denuvo_encode(const GameProfile *p,uint32_t record_crc_value,const PrivateStoreIdentity *id,unsigned char out[DENUVO_FILE_SIZE]){
 memset(out,0,DENUVO_FILE_SIZE);memcpy(out,DENUVO_MAGIC,8);store32(out+8,1);store32(out+12,DENUVO_FILE_SIZE);store32(out+16,p->appid);
 store32(out+24,record_crc_value);out[28]=p->sud;out[29]=p->cpu_cores;sidecar_bind(id,out+32);store32(out+20,record_crc(out,DENUVO_FILE_SIZE));
}
static int denuvo_apply(const unsigned char *d,size_t size,uint32_t record_crc_value,const PrivateStoreIdentity *id,GameProfile *p){
 unsigned char bound[24];sidecar_bind(id,bound);
 if(size!=DENUVO_FILE_SIZE||memcmp(d,DENUVO_MAGIC,8)||le32(d+8)!=1||le32(d+12)!=size||le32(d+16)!=p->appid||le32(d+20)!=record_crc(d,size)||
    le32(d+24)!=record_crc_value||d[28]>GAME_SUD_ON||d[29]>=GAME_CPU_CORES_COUNT||(!d[28]&&!d[29])||d[30]||d[31]||memcmp(d+32,bound,sizeof(bound)))return 0;
 p->sud=d[28];p->cpu_cores=d[29];return 1;
}
/* 1.4.6: live controller changes are opt-in per game. There is only one valid file for this record, so compare
 * the whole encoding on load. 1.4.5 ignores it and replacing the record invalidates it even for identical bytes. */
enum{PAD_SWITCH_FILE_SIZE=56,STAGE_PAD_SWITCH_KEPT=12};
static int pad_switch_name(uint32_t appid,char out[32]){
 char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}
 snprintf(out,32,"%s.h.bin",stem);return 0;
}
static void pad_switch_encode(uint32_t appid,uint32_t record_crc_value,const PrivateStoreIdentity *id,unsigned char out[PAD_SWITCH_FILE_SIZE]){
 memset(out,0,PAD_SWITCH_FILE_SIZE);memcpy(out,"PS5GPRH",8);store32(out+8,1);store32(out+12,PAD_SWITCH_FILE_SIZE);store32(out+16,appid);
 store32(out+24,record_crc_value);out[28]=1;sidecar_bind(id,out+32);store32(out+20,record_crc(out,PAD_SWITCH_FILE_SIZE));
}
/* Wine locale only. Like .h.bin, tied to the exact record so a rollback save cannot revive an old choice. */
enum{LOCALE_FILE_SIZE=56,STAGE_LOCALE_KEPT=13};
static int locale_name(uint32_t appid,char out[32]){
 char stem[GAME_ID_STEM_MAX];if(game_id_stem(appid,stem,sizeof(stem))<0){errno=EINVAL;return -1;}
 snprintf(out,32,"%s.l.bin",stem);return 0;
}
static void locale_encode(uint32_t appid,uint8_t row,uint32_t crc,const PrivateStoreIdentity *id,unsigned char out[LOCALE_FILE_SIZE]){
 memset(out,0,LOCALE_FILE_SIZE);memcpy(out,"PS5GPRL",8);store32(out+8,1);store32(out+12,LOCALE_FILE_SIZE);store32(out+16,appid);
 store32(out+24,crc);out[28]=row;sidecar_bind(id,out+32);store32(out+20,record_crc(out,LOCALE_FILE_SIZE));
}
int game_profile_store_open(PrivateStore *s,const char *dir){
 if(!s||!dir||dir[0]!='/'){errno=EINVAL;return -1;}
 if(mkdir(dir,0700)&&errno!=EEXIST)return -1;
 return private_store_open(s,dir,"profiles.lock");
}
int game_profile_load(PrivateStore *s,uint32_t appid,GameProfile *p){
 char name[32];if(!s||!p||record_name(appid,name))return -1;
 unsigned char data[GAME_PROFILE_RECORD_MAX];size_t size=0;
 int rc=private_store_read(s,name,data,sizeof(data),&size);
 if(rc==1){game_profile_init(p,appid);diag_emit(DIAG_PROFILE_STAGE,STAGE_ABSENT,0);return 1;}
 if(rc){int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_CORRUPT,error);errno=error;return -1;}
 GameProfile q;
 if(game_profile_decode(data,size,&q)||q.appid!=appid){
  int error=errno==ENOTSUP?ENOTSUP:EINVAL;diag_emit(DIAG_PROFILE_STAGE,error==ENOTSUP?STAGE_NEWER:STAGE_CORRUPT,error);errno=error;return -1;
 }
 char extra[32];unsigned char side[SIDECAR_MAX];size_t side_size=0;PrivateStoreIdentity id;
 if(!sidecar_name(appid,extra)&&!private_store_read(s,extra,side,sizeof(side),&side_size)&&!private_store_identity(s,name,&id))
  (void)sidecar_apply(side,side_size,le32(data+20),&id,&q);
 if(!refresh_name(appid,extra)&&!private_store_read(s,extra,side,sizeof(side),&side_size)&&!private_store_identity(s,name,&id))
  {PrivateStoreIdentity self;if(!private_store_identity(s,extra,&self)&&refresh_off(side,side_size,&self,appid,le32(data+20),&id,q.refresh))q.refresh=GAME_REFRESH_OFF;}   /* 1.4.4: "Wyjście 120 Hz: Wyłączone" */
 if(tracks_executable_pick(&q)&&!executable_pick_name(appid,extra)){
  char paths[2*GAME_PROFILE_PATH];size_t paths_size=0;
  int pick=private_store_read(s,extra,paths,sizeof(paths),&paths_size);
  q.executable_picked=(uint8_t)(pick<0||(!pick&&executable_pick_matches(paths,paths_size,q.executable)));
 }
 if(!denuvo_name(appid,extra)&&!private_store_read(s,extra,side,sizeof(side),&side_size)&&!private_store_identity(s,name,&id))
  (void)denuvo_apply(side,side_size,le32(data+20),&id,&q);   /* 1.4.5: "Denuvo: bezpośrednie wywołania", "Rdzenie CPU" */
 if(!pad_switch_name(appid,extra)&&!private_store_read(s,extra,side,sizeof(side),&side_size)&&side_size==PAD_SWITCH_FILE_SIZE&&!private_store_identity(s,name,&id)){
  unsigned char expected[PAD_SWITCH_FILE_SIZE];pad_switch_encode(appid,le32(data+20),&id,expected);
  q.pad_switch=!memcmp(side,expected,sizeof(expected));
 }
 if(!locale_name(appid,extra)&&!private_store_read(s,extra,side,LOCALE_FILE_SIZE,&side_size)&&side_size==LOCALE_FILE_SIZE&&
    side[28]&&side[28]<GAME_WINDOWS_LANGUAGES&&!private_store_identity(s,name,&id)){
  unsigned char expected[LOCALE_FILE_SIZE];locale_encode(appid,side[28],le32(data+20),&id,expected);
  if(!memcmp(side,expected,sizeof(expected)))q.windows_language=side[28];
 }
 *p=q;diag_emit(DIAG_PROFILE_STAGE,STAGE_LOADED,0);return 0;
}
int game_profile_save(PrivateStore *s,const GameProfile *p){
 char name[32];unsigned char data[GAME_PROFILE_RECORD_MAX],old[GAME_PROFILE_RECORD_MAX];size_t size=0,old_size=0;GameProfile compat;
 if(p&&game_profile_validate(p)){diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,EINVAL);errno=EINVAL;return -1;}
 if(p)record_compat(p,&compat);   /* batch targets: in the sidecar, the record stays readable by 1.4.2 */
 if(!s||!p||record_name(p->appid,name)||game_profile_encode(&compat,data,sizeof(data),&size)){int error=errno?errno:EINVAL;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
 int rc=private_store_read(s,name,old,sizeof(old),&old_size);
 if(!rc&&old_size>=12&&!memcmp(old,MAGIC,8)&&le32(old+8)>GAME_PROFILE_VERSION){diag_emit(DIAG_PROFILE_STAGE,STAGE_NEWER,ENOTSUP);errno=ENOTSUP;return -1;}
 /* An oversized record is not ours to replace (newer format or foreign); removal is explicit. */
 if(rc<0){int error=errno==EINVAL?EFBIG:errno;diag_emit(DIAG_PROFILE_STAGE,error==EFBIG?STAGE_NEWER:STAGE_SAVE_FAILED,error);errno=error;return -1;}
 char hz[32],pick[32];unsigned char yfile[REFRESH_FILE_MAX];
 int keep_pick=p->executable_picked&&tracks_executable_pick(p);
 if(refresh_name(p->appid,hz)||executable_pick_name(p->appid,pick)||
    (keep_pick&&executable_pick_save(s,pick,p,old,old_size))){
  int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;
 }
 /* 1.4.5: Wyłączone goes first as a pending "<stem>.y.bin" naming the record being replaced and the one about to be written: no
  * crash or failure from here on leaves anything but the old or the new state (its failed write: nothing changed) */
 if(p->refresh==GAME_REFRESH_OFF){PrivateStoreIdentity old_id;int have=!rc&&!private_store_identity(s,name,&old_id);
  refresh_encode_pending(p->appid,le32(data+20),have?&old_id:NULL,have&&old_size>=24?le32(old+20):0,have&&refresh_current(s,name,hz,old,old_size,p->appid),yfile);
  if(private_store_write(s,hz,yfile,REFRESH_PENDING_SIZE)){int error=errno?errno:EIO;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}}
 if(private_store_write(s,name,data,size)){int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
 if(!keep_pick)(void)private_store_remove(s,pick);
 if(p->refresh==GAME_REFRESH_OFF){PrivateStoreIdentity id;   /* final: bound to the record file just written (a failure: the pending file still holds Wyłączone) */
  if(private_store_identity(s,name,&id))diag_emit(DIAG_PROFILE_STAGE,STAGE_REFRESH_PENDING,errno?errno:EIO);
  else{refresh_encode(p->appid,le32(data+20),&id,yfile);if(private_store_write(s,hz,yfile,REFRESH_FILE_SIZE))diag_emit(DIAG_PROFILE_STAGE,STAGE_REFRESH_PENDING,errno?errno:EIO);}}
 else if(private_store_remove(s,hz))diag_emit(DIAG_PROFILE_STAGE,STAGE_REFRESH_KEPT,errno);   /* bound to the replaced record file: unused; the save stands */
 /* 1.4.5: "Denuvo: bezpośrednie wywołania" and "Rdzenie CPU", the same way (a failed write: the error after the sidecar) */
 char dn[32];unsigned char dfile[DENUVO_FILE_SIZE];int dn_error=0;
 if(denuvo_name(p->appid,dn)){int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
 if(denuvo_wanted(p)){PrivateStoreIdentity id;
  if(private_store_identity(s,name,&id))dn_error=errno?errno:EIO;
  else{denuvo_encode(p,le32(data+20),&id,dfile);if(private_store_write(s,dn,dfile,DENUVO_FILE_SIZE))dn_error=errno?errno:EIO;}}
 else if(private_store_remove(s,dn))diag_emit(DIAG_PROFILE_STAGE,STAGE_DENUVO_KEPT,errno);
 /* the sidecar after the record it names (a failure between: the record alone, its sidecar unused - the defaults) */
 char extra[32];unsigned char side[SIDECAR_MAX];
 if(sidecar_name(p->appid,extra)){int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
 /* bound to the record file just written (its identity unknown: a failure, the old sidecar no longer matches) */
 if(sidecar_wanted(p)){PrivateStoreIdentity id;
  if(private_store_identity(s,name,&id)){int error=errno?errno:EIO;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
  size_t side_size=sidecar_encode(p,le32(data+20),&id,side);
  if(private_store_write(s,extra,side,side_size)){int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}}
 else if(private_store_remove(s,extra)){int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
 if(pad_switch_name(p->appid,extra)){int error=errno;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
 if(p->pad_switch){PrivateStoreIdentity id;
  if(private_store_identity(s,name,&id)){int error=errno?errno:EIO;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
  pad_switch_encode(p->appid,le32(data+20),&id,side);
  if(private_store_write(s,extra,side,PAD_SWITCH_FILE_SIZE)){int error=errno?errno:EIO;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}}
 else if(private_store_remove(s,extra))diag_emit(DIAG_PROFILE_STAGE,STAGE_PAD_SWITCH_KEPT,errno);
 if(locale_name(p->appid,extra))return -1;
 if(p->windows_language){PrivateStoreIdentity id;
  if(private_store_identity(s,name,&id)){int error=errno?errno:EIO;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}
  locale_encode(p->appid,p->windows_language,le32(data+20),&id,side);
  if(private_store_write(s,extra,side,LOCALE_FILE_SIZE)){int error=errno?errno:EIO;diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,error);errno=error;return -1;}}
 else if(private_store_remove(s,extra))diag_emit(DIAG_PROFILE_STAGE,STAGE_LOCALE_KEPT,errno);
 if(dn_error){diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVE_FAILED,dn_error);errno=dn_error;return -1;}   /* the Denuvo file failed: after the sidecar */
 diag_emit(DIAG_PROFILE_STAGE,STAGE_SAVED,0);return 0;
}
int game_profile_remove(PrivateStore *s,uint32_t appid){
 char name[32],extra[32],hz[32],pick[32],dn[32],pad[32];
 if(!s||record_name(appid,name)||sidecar_name(appid,extra)||refresh_name(appid,hz)||executable_pick_name(appid,pick)||denuvo_name(appid,dn)||pad_switch_name(appid,pad))return -1;
 if(private_store_remove(s,name)||private_store_remove(s,extra)||private_store_remove(s,pick)||private_store_remove(s,dn))return -1;
 /* 1.4.5: the record is gone, so a "<stem>.y.bin" left behind is bound to a file that no longer exists (unused): the reset stands */
 if(private_store_remove(s,hz))diag_emit(DIAG_PROFILE_STAGE,STAGE_REFRESH_KEPT,errno);
 if(private_store_remove(s,pad))diag_emit(DIAG_PROFILE_STAGE,STAGE_PAD_SWITCH_KEPT,errno);
 if(!locale_name(appid,extra)&&private_store_remove(s,extra))diag_emit(DIAG_PROFILE_STAGE,STAGE_LOCALE_KEPT,errno);
 diag_emit(DIAG_PROFILE_STAGE,STAGE_REMOVED,0);return 0;
}
