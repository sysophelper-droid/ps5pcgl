/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Interface sounds: synthesis and the sceAudioOut thread | Dźwięki interfejsu: synteza i wątek sceAudioOut */
#include "ui_sound.h"
#include "diagnostics.h"
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* ---- synthesis (docs/UI_SOUNDS.md section 2): sine partials under an exponential decay, a 1 ms attack against clicks ---- */
typedef struct { float hz, hz_end, amp; unsigned at, frames; } Partial;
typedef struct { unsigned frames; Partial p[3]; } Shape;
static const Shape SHAPES[UI_SOUND_KIND_COUNT] = {
    [UI_SOUND_MOVE] = {1440u, {{2093.0f, 1975.5f, 0.10f, 0u, 1440u}, {4186.0f, 3951.0f, 0.025f, 0u, 720u}}},          /* ~30 ms tick */
    [UI_SOUND_TAB]  = {4080u, {{1046.5f, 1046.5f, 0.09f, 0u, 1920u}, {1568.0f, 1568.0f, 0.10f, 1680u, 2400u},
                               {3136.0f, 3136.0f, 0.02f, 1680u, 1200u}}},                                                /* ~85 ms, two tones */
};
unsigned ui_sound_frames(int kind){return kind>UI_SOUND_NONE&&kind<UI_SOUND_KIND_COUNT?SHAPES[kind].frames:0u;}
static float partial(const Partial *p,unsigned f){
    if(!p->frames||f<p->at||f>=p->at+p->frames)return 0.0f;
    float t=(float)(f-p->at)/(float)UI_SOUND_RATE,len=(float)p->frames/(float)UI_SOUND_RATE,x=t/len;
    float phase=2.0f*3.14159265f*(p->hz*t+(p->hz_end-p->hz)*t*x*0.5f);   /* linear glide hz -> hz_end */
    float env=expf(-5.0f*x)*(t<0.001f?t/0.001f:1.0f)*(1.0f-x);
    return p->amp*env*sinf(phase);}
unsigned ui_sound_render(int kind,unsigned start,int16_t *out,unsigned count){
    unsigned frames=ui_sound_frames(kind),live=0;if(!out)return 0;
    for(unsigned i=0;i<count;++i){unsigned f=start+i;float v=0.0f;
        if(f<frames){const Shape *s=&SHAPES[kind];for(unsigned k=0;k<3;++k)v+=partial(&s->p[k],f);++live;}
        if(v>0.98f)v=0.98f;else if(v<-0.98f)v=-0.98f;int16_t sample=(int16_t)lrintf(v*32767.0f);out[2*i]=out[2*i+1]=sample;}
    return live;}

struct UiSound {
    pthread_mutex_t lock; pthread_cond_t wake; pthread_t thread;
    int started, quit, pending, failed; unsigned played;
};
unsigned ui_sound_played(const UiSound *s){if(!s)return 0;pthread_mutex_lock((pthread_mutex_t *)&s->lock);unsigned n=s->played;pthread_mutex_unlock((pthread_mutex_t *)&s->lock);return n;}

#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
/* libSceAudioOut (linked as a system import; constants as in the SDL PS5 audio backend). */
int sceAudioOutInit(void);
int sceAudioOutOpen(int user,int type,int index,unsigned len,unsigned freq,unsigned param);
int sceAudioOutOutput(int handle,const void *ptr);
int sceAudioOutClose(int handle);
#define AUDIO_USER_SYSTEM 0xff
#define AUDIO_PORT_MAIN 0
#define AUDIO_S16_STEREO 1
#define TAIL_GRAINS 2u   /* silence after a sound, so the port does not stop on a partial buffer */
static void fail(UiSound *s,int code,int rc){pthread_mutex_lock(&s->lock);s->failed=1;s->pending=0;pthread_mutex_unlock(&s->lock);diag_emit(DIAG_UI_SOUND,code,rc);}
static void *worker(void *arg){
    UiSound *s=arg;int handle=-1;static int16_t grain[UI_SOUND_GRAIN*2];
    for(;;){
        pthread_mutex_lock(&s->lock);while(!s->quit&&!s->pending)pthread_cond_wait(&s->wake,&s->lock);
        if(s->quit){pthread_mutex_unlock(&s->lock);break;}
        int kind=s->pending;s->pending=0;pthread_mutex_unlock(&s->lock);
        if(handle<0){
            /* A failed init is only reported (another part of the process may have initialized AudioOut already);
             * the open decides. */
            int rc=sceAudioOutInit();if(rc<0)diag_emit(DIAG_UI_SOUND,UI_SOUND_D_INIT_FAILED,rc);
            handle=sceAudioOutOpen(AUDIO_USER_SYSTEM,AUDIO_PORT_MAIN,0,UI_SOUND_GRAIN,UI_SOUND_RATE,AUDIO_S16_STEREO);
            if(handle<0){fail(s,UI_SOUND_D_OPEN_FAILED,handle);break;}
            diag_emit(DIAG_UI_SOUND,UI_SOUND_D_OPENED,0);
        }
        unsigned at=0,tail=0;int ok=1;
        while(tail<TAIL_GRAINS){
            if(!ui_sound_render(kind,at,grain,UI_SOUND_GRAIN))++tail;else tail=0;
            int rc=sceAudioOutOutput(handle,grain);if(rc<0){fail(s,UI_SOUND_D_OUTPUT_FAILED,rc);ok=0;break;}
            at+=UI_SOUND_GRAIN;
            pthread_mutex_lock(&s->lock);int next=s->pending,quit=s->quit;if(next){s->pending=0;}pthread_mutex_unlock(&s->lock);
            if(quit)break;if(next){kind=next;at=0;tail=0;pthread_mutex_lock(&s->lock);++s->played;pthread_mutex_unlock(&s->lock);}
        }
        if(!ok)break;
        pthread_mutex_lock(&s->lock);++s->played;pthread_mutex_unlock(&s->lock);
    }
    if(handle>=0)(void)sceAudioOutClose(handle);
    return NULL;}
#endif

UiSound *ui_sound_create(void){
    UiSound *s=calloc(1,sizeof(*s));if(!s)return NULL;
    pthread_mutex_init(&s->lock,NULL);pthread_cond_init(&s->wake,NULL);
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
    pthread_attr_t attr;int attr_ok=!pthread_attr_init(&attr);if(attr_ok)(void)pthread_attr_setstacksize(&attr,64u*1024u);
    if(pthread_create(&s->thread,attr_ok?&attr:NULL,worker,s)){s->failed=1;diag_emit(DIAG_UI_SOUND,UI_SOUND_D_THREAD_FAILED,0);}else s->started=1;
    if(attr_ok)pthread_attr_destroy(&attr);
#else
    s->failed=1;   /* silent: no audio port outside the native app */
#endif
    return s;}
void ui_sound_play(UiSound *s,int kind){
    if(!s||!ui_sound_frames(kind))return;
    pthread_mutex_lock(&s->lock);if(!s->failed){s->pending=kind;pthread_cond_signal(&s->wake);}pthread_mutex_unlock(&s->lock);}
void ui_sound_destroy(UiSound *s){
    if(!s)return;
    pthread_mutex_lock(&s->lock);s->quit=1;pthread_cond_signal(&s->wake);pthread_mutex_unlock(&s->lock);
    if(s->started)pthread_join(s->thread,NULL);
    pthread_cond_destroy(&s->wake);pthread_mutex_destroy(&s->lock);free(s);}
