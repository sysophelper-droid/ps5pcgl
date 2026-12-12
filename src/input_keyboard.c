/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(platform): USB keyboard input in the application's text fields | Klawiatura USB w polach tekstowych aplikacji
 * USB keyboard in the application's text fields (docs/TEXT_INPUT.md). The state layout and the system-module path follow
 * prospero-win's native/pw_hid_ps5.c (LGPL-2.1+, item 55a, works on the console); written anew here. No key or character
 * is ever logged: only the KBD_DIAG_* codes. */
#include "input_keyboard.h"
#include "diagnostics.h"
#include <string.h>

/* ---------- pure part: layout, mapping, presses and repeat ---------- */
int kbd_parse_state(const uint8_t *state, KbdReport *out, int32_t *count)
{
    memset(out,0,sizeof(*out));
    int32_t keys;memcpy(&keys,state+20,4);if(count)*count=keys;
    if(!state[16])return 0;                                     /* connected */
    if(keys<0)keys=0;if(keys>(int32_t)KBD_KEYS)keys=(int32_t)KBD_KEYS;
    uint32_t modifiers;memcpy(&modifiers,state+28,4);out->modifiers=(uint8_t)modifiers;out->connected=1;
    for(int32_t i=0;i<keys;++i){uint16_t u;memcpy(&u,state+32+2*i,2);out->keys[i]=u<=0xffu?u:0;}
    return 1;
}
/* US layout: usages 0x1e..0x38 without and with Shift (0x28..0x2b are keys, not characters). */
static const char plain_row[]="1234567890\0\0\0\0 -=[]\\\\;'`,./",shift_row[]="!@#$%^&*()\0\0\0\0 _+{}||:\"~<>?";
/* Polish programmer's: right Alt + a c e l n o s x z -> ą ć ę ł ń ó ś ź ż. */
static const struct { char key; const char *small, *capital; } polish[]={{'a',"ą","Ą"},{'c',"ć","Ć"},{'e',"ę","Ę"},{'l',"ł","Ł"},
    {'n',"ń","Ń"},{'o',"ó","Ó"},{'s',"ś","Ś"},{'x',"ź","Ź"},{'z',"ż","Ż"}};
static int set_char(KbdEvent *e,const char *t){size_t n=strlen(t);if(!n||n>=sizeof(e->text))return 0;e->kind=KBD_CHAR;memcpy(e->text,t,n);e->text[n]=0;return 1;}
int kbd_map(uint16_t u, uint8_t m, int caps, KbdEvent *e)
{
    memset(e,0,sizeof(*e));
    static const struct { uint16_t usage; uint8_t kind; } keys[]={{0x28,KBD_ENTER},{0x58,KBD_ENTER},{0x29,KBD_ESCAPE},{0x2a,KBD_BACKSPACE},
        {0x2b,KBD_TAB},{0x4c,KBD_DELETE},{0x4f,KBD_RIGHT},{0x50,KBD_LEFT},{0x51,KBD_DOWN},{0x52,KBD_UP},{0x4a,KBD_HOME},{0x4d,KBD_END}};
    for(unsigned i=0;i<sizeof(keys)/sizeof(keys[0]);++i)if(keys[i].usage==u){e->kind=keys[i].kind;return 1;}
    int shift=!!(m&(KBD_MOD_LSHIFT|KBD_MOD_RSHIFT));
    /* AltGr: right Alt, or Ctrl + left Alt (Windows' equivalent). Other Ctrl/Alt/GUI chords type nothing. */
    int altgr=(m&KBD_MOD_RALT)||((m&(KBD_MOD_LCTRL|KBD_MOD_RCTRL))&&(m&KBD_MOD_LALT));
    if(!altgr&&(m&(KBD_MOD_LCTRL|KBD_MOD_RCTRL|KBD_MOD_LALT|KBD_MOD_LGUI|KBD_MOD_RGUI)))return 0;
    if(u>=0x04&&u<=0x1d){
        char letter=(char)('a'+(u-0x04));int capital=shift!=!!caps;
        if(altgr){for(unsigned i=0;i<sizeof(polish)/sizeof(polish[0]);++i)if(polish[i].key==letter)return set_char(e,capital?polish[i].capital:polish[i].small);return 0;}
        char t[2]={capital?(char)(letter-'a'+'A'):letter,0};return set_char(e,t);
    }
    if(altgr)return 0;
    if(u>=0x1e&&u<=0x38){char c=(shift?shift_row:plain_row)[u-0x1e];if(!c)return 0;char t[2]={c,0};return set_char(e,t);}
    if(u==0x64){char t[2]={shift?'|':'\\',0};return set_char(e,t);}   /* non-US backslash */
    /* Keypad: always digits (the Num Lock state of the system is not read). */
    static const char keypad[]="/*-+\0" "1234567890.";   /* 0x54..0x63 */
    if(u>=0x54&&u<=0x63){char c=keypad[u-0x54];if(!c)return 0;char t[2]={c,0};return set_char(e,t);}
    return 0;
}
static int repeats(uint16_t u){return (u>=0x04&&u<=0x27)||(u>=0x2a&&u<=0x38)||u==0x4c||u==0x4f||u==0x50||u==0x64||(u>=0x54&&u<=0x63&&u!=0x58);}
static int held(const uint16_t *keys,uint16_t u){for(unsigned i=0;i<KBD_KEYS;++i)if(keys[i]==u)return 1;return 0;}
unsigned kbd_feed(KbdTracker *t, const KbdReport *r, uint64_t now, KbdEvent *out, unsigned cap)
{
    unsigned n=0;
    if(!r->connected){memset(t->held,0,sizeof(t->held));t->repeat_usage=0;return 0;}
    for(unsigned i=0;i<KBD_KEYS;++i)if(r->keys[i]>=1&&r->keys[i]<=3)return 0;   /* rollover/errors: keep the last state */
    for(unsigned i=0;i<KBD_KEYS;++i){
        uint16_t u=r->keys[i];if(!u||held(t->held,u))continue;
        if(u==0x39){t->caps=!t->caps;continue;}
        if(n<cap&&kbd_map(u,r->modifiers,t->caps,&out[n]))++n;
        if(repeats(u)){t->repeat_usage=u;t->repeat_at=now+KBD_REPEAT_DELAY_MS;}
    }
    if(t->repeat_usage&&!held(r->keys,t->repeat_usage))t->repeat_usage=0;
    else if(t->repeat_usage&&now>=t->repeat_at){
        if(n<cap&&kbd_map(t->repeat_usage,r->modifiers,t->caps,&out[n]))++n;
        t->repeat_at=now+KBD_REPEAT_RATE_MS;
    }
    memcpy(t->held,r->keys,sizeof(t->held));
    return n;
}
void kbd_wipe(KbdEvent *e, unsigned count){volatile char *p=(volatile char *)e;for(size_t i=0;i<(size_t)count*sizeof(*e);++i)p[i]=0;}

/* ---------- platform: libSceKeyboard as a system module ---------- */
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP && !defined(KBD_HOST_TEST)
int sceSysmoduleLoadModule(uint16_t id);
int sceSysmoduleGetModuleHandleInternal(uint32_t id,int32_t *handle);
int sceKernelDlsym(int handle,const char *symbol,void **address);
#define KBD_SYSMODULE 0x0106u      /* libSceKeyboard; loading it by path is refused (0x80020063, prospero-win) */
static int preload_status=1;       /* 1: not preloaded; else the status of the early sceSysmoduleLoadModule */
void kbd_preload(void){int (*volatile load)(uint16_t)=sceSysmoduleLoadModule;if(load)preload_status=load(KBD_SYSMODULE);}
static void resolve(KbdContext *k)
{
    int (*volatile load)(uint16_t)=sceSysmoduleLoadModule;
    int (*volatile handle_of)(uint32_t,int32_t *)=sceSysmoduleGetModuleHandleInternal;
    int (*volatile lookup)(int,const char *,void **)=sceKernelDlsym;
    if(!load||!handle_of||!lookup){diag_emit(DIAG_INPUT_RAW,KBD_DIAG_UNAVAILABLE,1);return;}
    int status=preload_status!=1?preload_status:load(KBD_SYSMODULE);diag_emit(DIAG_INPUT_RAW,KBD_DIAG_MODULE,status);
    int32_t h=-1;
    if(handle_of(KBD_SYSMODULE,&h)||h<0){h=-1;if(handle_of(0x80000000u|KBD_SYSMODULE,&h)||h<0)h=-1;}
    if(h<0){diag_emit(DIAG_INPUT_RAW,KBD_DIAG_UNAVAILABLE,2);return;}
    void *a=NULL,*b=NULL,*c=NULL,*d=NULL;
    if(lookup(h,"sceKeyboardInit",&a))a=NULL;
    if(lookup(h,"sceKeyboardOpen",&b))b=NULL;
    if(lookup(h,"sceKeyboardReadState",&c))c=NULL;
    if(lookup(h,"sceKeyboardClose",&d))d=NULL;
    diag_emit(DIAG_INPUT_RAW,KBD_DIAG_SYMBOLS,(a?1:0)|(b?2:0)|(c?4:0)|(d?8:0));
    k->ops.init=(int(*)(void))a;k->ops.open=(int(*)(int32_t,int32_t,int32_t,void *))b;
    k->ops.read_state=(int(*)(int32_t,void *))c;k->ops.close=(int(*)(int32_t))d;
    k->available=b&&c;
    if(!k->available)diag_emit(DIAG_INPUT_RAW,KBD_DIAG_UNAVAILABLE,3);
}
#else
void kbd_preload(void){}
static void resolve(KbdContext *k){(void)k;}   /* host: no keyboard unless a test sets its functions */
#endif

void kbd_init(KbdContext *k){memset(k,0,sizeof(*k));k->handle=-1;k->user=-1;}
void kbd_set_ops(KbdContext *k, const KbdOps *ops){k->ops=*ops;k->resolved=1;k->available=ops->open&&ops->read_state;}
static void release(KbdContext *k,int reason)
{
    if(k->handle>=0){if(k->ops.close)(void)k->ops.close(k->handle);diag_emit(DIAG_INPUT_RAW,KBD_DIAG_RELEASED,reason);}
    if(k->connected)diag_emit(DIAG_INPUT_RAW,KBD_DIAG_DISCONNECTED,0);
    k->handle=-1;k->connected=0;memset(&k->tracker.held,0,sizeof(k->tracker.held));k->tracker.repeat_usage=0;
}
unsigned kbd_poll(KbdContext *k, int user, int enabled, uint64_t now, KbdEvent *out, unsigned cap)
{
    if(!k)return 0;
    if(!enabled||user<0){if(k->handle>=0||k->connected)release(k,user<0?2:1);k->user=user;k->retry_at=0;return 0;}
    if(user!=k->user){if(k->handle>=0)release(k,2);k->user=user;k->retry_at=0;k->last_open_error=0;}
    if(!k->resolved){k->resolved=1;resolve(k);}
    if(!k->available)return 0;
    if(k->handle<0){
        if(now<k->retry_at)return 0;
        k->retry_at=now+KBD_RETRY_MS;
        if(!k->initialized){k->initialized=1;int rc=k->ops.init?k->ops.init():0;diag_emit(DIAG_INPUT_RAW,KBD_DIAG_INIT,rc);}
        uint8_t param[8]={0};
        int h=k->ops.open(user,0,0,param);
        if(h<0){if(h!=k->last_open_error)diag_emit(DIAG_INPUT_RAW,KBD_DIAG_OPEN_FAILED,h);k->last_open_error=h;return 0;}
        k->handle=h;k->last_open_error=0;diag_emit(DIAG_INPUT_RAW,KBD_DIAG_OPENED,h);
    }
    uint8_t state[KBD_STATE_BYTES];memset(state,0,sizeof(state));
    int rc=k->ops.read_state(k->handle,state);
    if(rc){diag_emit(DIAG_INPUT_RAW,KBD_DIAG_READ_FAILED,rc);release(k,0);k->retry_at=now+KBD_RETRY_MS;return 0;}
    KbdReport r;int32_t count=0;
    int connected=kbd_parse_state(state,&r,&count);
    if(connected!=k->connected){k->connected=connected;diag_emit(DIAG_INPUT_RAW,connected?KBD_DIAG_CONNECTED:KBD_DIAG_DISCONNECTED,0);}
    if(connected&&count&&k->layout_dumps<(int)KBD_LAYOUT_DUMPS){++k->layout_dumps;diag_emit(DIAG_INPUT_RAW,KBD_DIAG_LAYOUT,count);}
    unsigned n=kbd_feed(&k->tracker,&r,now,out,cap);
    volatile uint8_t *p=state;for(size_t i=0;i<sizeof(state);++i)p[i]=0;
    memset(&r,0,sizeof(r));
    return n;
}
void kbd_close(KbdContext *k){if(!k)return;if(k->handle>=0)release(k,3);k->connected=0;}
