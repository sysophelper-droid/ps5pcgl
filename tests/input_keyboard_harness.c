/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness of input_keyboard.c (docs/TEXT_INPUT.md): layout, HID mapping, presses, repeat, Caps Lock, Polish letters,
 * and the platform loop over fake keyboard functions (open failures, hot-plug, read errors, release for a game). */
#include "input_keyboard.h"
#include "diagnostics.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static int diags[256][2];static unsigned diag_count;
void diag_emit(diag_event event,int result,int error){assert(event==DIAG_INPUT_RAW);if(diag_count<256){diags[diag_count][0]=result;diags[diag_count][1]=error;}++diag_count;}
static int seen(int code,int value){for(unsigned i=0;i<diag_count&&i<256;++i)if(diags[i][0]==code&&diags[i][1]==value)return 1;return 0;}
static int count_of(int code){int n=0;for(unsigned i=0;i<diag_count&&i<256;++i)n+=diags[i][0]==code;return n;}
static const char *map(uint16_t u,uint8_t m,int caps){static KbdEvent e;if(!kbd_map(u,m,caps,&e))return NULL;return e.kind==KBD_CHAR?e.text:"<key>";}
static int kind(uint16_t u){KbdEvent e;return kbd_map(u,0,0,&e)?e.kind:-1;}
static KbdReport report(uint8_t mods,uint16_t a,uint16_t b){KbdReport r;memset(&r,0,sizeof(r));r.connected=1;r.modifiers=mods;r.keys[0]=a;r.keys[1]=b;return r;}
/* fake system functions */
static int fake_open_rc=-1,fake_read_rc=0,fake_connected=1,fake_opens,fake_closes,fake_inits;static uint16_t fake_keys[2];static uint8_t fake_mods;
static int f_init(void){++fake_inits;return 0;}
static int f_open(int32_t user,int32_t type,int32_t index,void *param){assert(user==7&&!type&&!index&&param);++fake_opens;return fake_open_rc;}
static int f_read(int32_t h,void *state){assert(h==5);if(fake_read_rc)return fake_read_rc;uint8_t *s=state;s[16]=(uint8_t)fake_connected;
    int32_t n=(fake_keys[0]!=0)+(fake_keys[1]!=0);memcpy(s+20,&n,4);uint32_t m=fake_mods;memcpy(s+28,&m,4);memcpy(s+32,fake_keys,4);return 0;}
static int f_close(int32_t h){assert(h==5);++fake_closes;return 0;}
int main(void)
{
    /* layout */
    uint8_t st[KBD_STATE_BYTES]={0};KbdReport r;int32_t n=0;
    st[16]=1;n=3;memcpy(st+20,&n,4);uint32_t m=KBD_MOD_LSHIFT;memcpy(st+28,&m,4);uint16_t k[3]={0x04,0x1e,0x123};memcpy(st+32,k,6);
    assert(kbd_parse_state(st,&r,&n)==1&&n==3&&r.connected&&r.modifiers==KBD_MOD_LSHIFT&&r.keys[0]==4&&r.keys[1]==0x1e&&r.keys[2]==0&&!r.keys[3]);
    n=99;memcpy(st+20,&n,4);assert(kbd_parse_state(st,&r,NULL)==1);              /* count clamped to 16 */
    n=-4;memcpy(st+20,&n,4);assert(kbd_parse_state(st,&r,NULL)==1&&!r.keys[0]);
    st[16]=0;assert(kbd_parse_state(st,&r,&n)==0&&!r.connected);
    /* US layout */
    assert(!strcmp(map(0x04,0,0),"a")&&!strcmp(map(0x1d,0,0),"z")&&!strcmp(map(0x04,KBD_MOD_LSHIFT,0),"A")&&!strcmp(map(0x04,0,1),"A"));
    assert(!strcmp(map(0x04,KBD_MOD_RSHIFT,1),"a"));                                 /* Shift with Caps Lock: small */
    assert(!strcmp(map(0x1e,0,0),"1")&&!strcmp(map(0x27,0,0),"0")&&!strcmp(map(0x1e,KBD_MOD_LSHIFT,0),"!")&&!strcmp(map(0x1f,KBD_MOD_LSHIFT,0),"@"));
    assert(!strcmp(map(0x1e,0,1),"1"));                                              /* Caps Lock: letters only */
    assert(!strcmp(map(0x2c,0,0)," ")&&!strcmp(map(0x2d,0,0),"-")&&!strcmp(map(0x2d,KBD_MOD_LSHIFT,0),"_")&&!strcmp(map(0x2e,0,0),"="));
    assert(!strcmp(map(0x2f,0,0),"[")&&!strcmp(map(0x30,KBD_MOD_LSHIFT,0),"}")&&!strcmp(map(0x31,0,0),"\\")&&!strcmp(map(0x31,KBD_MOD_LSHIFT,0),"|"));
    assert(!strcmp(map(0x33,0,0),";")&&!strcmp(map(0x34,KBD_MOD_LSHIFT,0),"\"")&&!strcmp(map(0x35,KBD_MOD_LSHIFT,0),"~")&&!strcmp(map(0x38,KBD_MOD_LSHIFT,0),"?"));
    assert(!strcmp(map(0x36,0,0),",")&&!strcmp(map(0x37,0,0),".")&&!strcmp(map(0x64,0,0),"\\"));
    assert(!strcmp(map(0x59,0,0),"1")&&!strcmp(map(0x62,0,0),"0")&&!strcmp(map(0x63,0,0),".")&&!strcmp(map(0x54,0,0),"/")&&!strcmp(map(0x57,0,0),"+"));
    /* Polish programmer's: right Alt, or Ctrl + left Alt */
    assert(!strcmp(map(0x04,KBD_MOD_RALT,0),"ą")&&!strcmp(map(0x06,KBD_MOD_RALT,0),"ć")&&!strcmp(map(0x08,KBD_MOD_RALT,0),"ę"));
    assert(!strcmp(map(0x0f,KBD_MOD_RALT,0),"ł")&&!strcmp(map(0x11,KBD_MOD_RALT,0),"ń")&&!strcmp(map(0x12,KBD_MOD_RALT,0),"ó"));
    assert(!strcmp(map(0x16,KBD_MOD_RALT,0),"ś")&&!strcmp(map(0x1b,KBD_MOD_RALT,0),"ź")&&!strcmp(map(0x1d,KBD_MOD_RALT,0),"ż"));
    assert(!strcmp(map(0x1d,KBD_MOD_RALT|KBD_MOD_LSHIFT,0),"Ż")&&!strcmp(map(0x04,KBD_MOD_RALT,1),"Ą")&&!strcmp(map(0x04,KBD_MOD_LCTRL|KBD_MOD_LALT,0),"ą"));
    assert(!map(0x05,KBD_MOD_RALT,0)&&!map(0x1e,KBD_MOD_RALT,0));                /* no Polish letter: nothing */
    /* chords and other keys type nothing */
    assert(!map(0x06,KBD_MOD_LCTRL,0)&&!map(0x06,KBD_MOD_LGUI,0)&&!map(0x06,KBD_MOD_LALT,0)&&!map(0x39,0,0)&&!map(0x3a,0,0)&&!map(0xe0,0,0)&&!map(0,0,0));
    assert(kind(0x28)==KBD_ENTER&&kind(0x58)==KBD_ENTER&&kind(0x29)==KBD_ESCAPE&&kind(0x2a)==KBD_BACKSPACE&&kind(0x4c)==KBD_DELETE);
    assert(kind(0x50)==KBD_LEFT&&kind(0x4f)==KBD_RIGHT&&kind(0x4a)==KBD_HOME&&kind(0x4d)==KBD_END&&kind(0x52)==KBD_UP&&kind(0x51)==KBD_DOWN&&kind(0x2b)==KBD_TAB);
    assert(kind(0x28)==kind(0x28)&&map(0x2a,KBD_MOD_LCTRL,0));                     /* keys work with modifiers */
    /* presses, repeat, Caps Lock, rollover */
    KbdTracker t;memset(&t,0,sizeof(t));KbdEvent ev[KBD_EVENTS];KbdReport none=report(0,0,0);
    r=report(0,0x04,0);assert(kbd_feed(&t,&r,1000,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"a"));
    assert(kbd_feed(&t,&r,1100,ev,KBD_EVENTS)==0);                                    /* held: no new press */
    assert(kbd_feed(&t,&r,1000+KBD_REPEAT_DELAY_MS,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"a"));   /* repeat after the delay */
    assert(kbd_feed(&t,&r,1000+KBD_REPEAT_DELAY_MS+10,ev,KBD_EVENTS)==0);
    assert(kbd_feed(&t,&r,1000+KBD_REPEAT_DELAY_MS+KBD_REPEAT_RATE_MS,ev,KBD_EVENTS)==1);
    r=report(0,0x04,0x05);assert(kbd_feed(&t,&r,3000,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"b"));   /* the newest key repeats */
    assert(kbd_feed(&t,&r,3000+KBD_REPEAT_DELAY_MS,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"b"));
    r=report(0,0x01,0x01);assert(kbd_feed(&t,&r,4000,ev,KBD_EVENTS)==0);             /* rollover: ignored */
    r=report(0,0x04,0x05);assert(kbd_feed(&t,&r,4001,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"b"));   /* same keys: no new press, the repeat goes on */
    assert(kbd_feed(&t,&none,4002,ev,KBD_EVENTS)==0&&!t.repeat_usage);
    r=report(0,0x39,0);assert(kbd_feed(&t,&r,5000,ev,KBD_EVENTS)==0&&t.caps==1);
    assert(kbd_feed(&t,&r,5000+KBD_REPEAT_DELAY_MS*2,ev,KBD_EVENTS)==0&&t.caps==1);   /* Caps Lock does not repeat */
    (void)kbd_feed(&t,&none,6000,ev,KBD_EVENTS);
    r=report(0,0x06,0);assert(kbd_feed(&t,&r,6001,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"C"));
    r=report(0,0x28,0);(void)kbd_feed(&t,&none,6002,ev,KBD_EVENTS);assert(kbd_feed(&t,&r,6003,ev,KBD_EVENTS)==1&&ev[0].kind==KBD_ENTER);
    assert(kbd_feed(&t,&r,9000,ev,KBD_EVENTS)==0);                                    /* Enter does not repeat */
    r=report(0,0x2a,0);(void)kbd_feed(&t,&none,9001,ev,KBD_EVENTS);assert(kbd_feed(&t,&r,9002,ev,KBD_EVENTS)==1&&ev[0].kind==KBD_BACKSPACE);
    assert(kbd_feed(&t,&r,9002+KBD_REPEAT_DELAY_MS,ev,KBD_EVENTS)==1&&ev[0].kind==KBD_BACKSPACE);
    KbdReport gone;memset(&gone,0,sizeof(gone));assert(kbd_feed(&t,&gone,9999,ev,KBD_EVENTS)==0&&!t.repeat_usage&&!t.held[0]);
    r=report(0,0x04,0x05);(void)kbd_feed(&t,&none,10000,ev,KBD_EVENTS);assert(kbd_feed(&t,&r,10001,ev,1)==1);   /* capacity respected */
    kbd_wipe(ev,KBD_EVENTS);for(unsigned i=0;i<KBD_EVENTS;++i)assert(!ev[i].kind&&!ev[i].text[0]);
    /* platform loop over fake functions */
    KbdContext c;kbd_init(&c);
    assert(kbd_poll(&c,7,1,0,ev,KBD_EVENTS)==0&&!c.available);                        /* host: no keyboard, no error */
    KbdOps ops={f_init,f_open,f_read,f_close};kbd_set_ops(&c,&ops);
    assert(kbd_poll(&c,7,1,100,ev,KBD_EVENTS)==0&&fake_opens==1&&fake_inits==1&&seen(KBD_DIAG_OPEN_FAILED,-1));
    assert(kbd_poll(&c,7,1,200,ev,KBD_EVENTS)==0&&fake_opens==1);                    /* waits KBD_RETRY_MS */
    assert(kbd_poll(&c,7,1,100+KBD_RETRY_MS,ev,KBD_EVENTS)==0&&fake_opens==2&&count_of(KBD_DIAG_OPEN_FAILED)==1);   /* same failure: logged once */
    fake_open_rc=5;fake_keys[0]=0x0b;
    assert(kbd_poll(&c,7,1,100+2*KBD_RETRY_MS,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"h")&&seen(KBD_DIAG_OPENED,5)&&seen(KBD_DIAG_CONNECTED,0)&&fake_inits==1);
    assert(seen(KBD_DIAG_LAYOUT,1));
    fake_keys[0]=0;assert(kbd_poll(&c,7,1,5000,ev,KBD_EVENTS)==0);
    fake_connected=0;assert(kbd_poll(&c,7,1,5001,ev,KBD_EVENTS)==0&&seen(KBD_DIAG_DISCONNECTED,0)&&!c.connected);   /* unplugged */
    fake_connected=1;fake_keys[0]=0x0c;assert(kbd_poll(&c,7,1,5002,ev,KBD_EVENTS)==1&&!strcmp(ev[0].text,"i"));       /* plugged in again */
    fake_read_rc=-77;assert(kbd_poll(&c,7,1,5003,ev,KBD_EVENTS)==0&&seen(KBD_DIAG_READ_FAILED,-77)&&fake_closes==1&&c.handle<0);
    fake_read_rc=0;assert(kbd_poll(&c,7,1,5004,ev,KBD_EVENTS)==0&&fake_opens==3);    /* waits before opening again */
    assert(kbd_poll(&c,7,1,5003+KBD_RETRY_MS,ev,KBD_EVENTS)==1&&fake_opens==4&&!strcmp(ev[0].text,"i"));   /* held key counts as a new press after reopen */
    assert(kbd_poll(&c,7,0,9000,ev,KBD_EVENTS)==0&&fake_closes==2&&seen(KBD_DIAG_RELEASED,1)&&c.handle<0);   /* a game starts */
    assert(kbd_poll(&c,7,0,9001,ev,KBD_EVENTS)==0&&fake_opens==4);
    assert(kbd_poll(&c,7,1,9002,ev,KBD_EVENTS)==1&&fake_opens==5);
    assert(kbd_poll(&c,-1,1,9003,ev,KBD_EVENTS)==0&&fake_closes==3&&seen(KBD_DIAG_RELEASED,2));   /* no foreground user */
    kbd_close(&c);assert(fake_closes==3);
    assert(kbd_poll(&c,7,1,99999,ev,KBD_EVENTS)==1);kbd_close(&c);assert(fake_closes==4&&seen(KBD_DIAG_RELEASED,3));
    assert(kbd_poll(NULL,7,1,0,ev,KBD_EVENTS)==0);
    puts("ok");return 0;
}
