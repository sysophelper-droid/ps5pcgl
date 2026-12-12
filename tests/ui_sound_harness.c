/* SPDX-License-Identifier: GPL-3.0-or-later
 * Interface sounds (src/ui_sound.c, docs/UI_SOUNDS.md): prints one JSON line per sound kind with its length and the
 * properties of the rendered samples; then checks the host object (silent: no port outside the native app). */
#include "ui_sound.h"
#include "diagnostics.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event e,int r,int x){(void)e;(void)r;(void)x;}
int main(void){
    static int16_t buf[(UI_SOUND_FRAMES_MAX+UI_SOUND_GRAIN)*2];
    for(int kind=0;kind<=UI_SOUND_KIND_COUNT;++kind){
        unsigned frames=ui_sound_frames(kind),total=frames+UI_SOUND_GRAIN;memset(buf,0x55,sizeof(buf));
        /* rendered in grains like the worker: the result must not depend on the split */
        unsigned live=0;for(unsigned at=0;at<total;at+=UI_SOUND_GRAIN)live+=ui_sound_render(kind,at,buf+2*at,UI_SOUND_GRAIN);
        int peak=0,first=abs(buf[0]),tail=0,stereo=1;long long energy=0;
        for(unsigned i=0;i<total;++i){int l=buf[2*i],r=buf[2*i+1];if(l!=r)stereo=0;if(abs(l)>peak)peak=abs(l);energy+=(long long)l*l;
            if(i>=frames&&l)tail=1;}
        int16_t once[64*2];unsigned split=ui_sound_render(kind,100,once,64);int same=!memcmp(once,buf+200,sizeof(once))||!frames;
        printf("{\"kind\":%d,\"frames\":%u,\"live\":%u,\"peak\":%d,\"first\":%d,\"tail\":%d,\"mono\":%d,\"energy\":%lld,\"same\":%d,\"split\":%u}\n",
               kind,frames,live,peak,first,tail,stereo,energy,same,split);
    }
    if(ui_sound_render(UI_SOUND_MOVE,0,NULL,16))return 3;
    UiSound *s=ui_sound_create();if(!s)return 4;
    for(int i=0;i<100;++i)ui_sound_play(s,i%4);
    if(ui_sound_played(s))return 5;   /* host: silent object, nothing played */
    ui_sound_destroy(s);ui_sound_destroy(NULL);ui_sound_play(NULL,UI_SOUND_MOVE);
    puts("{\"host\":\"silent\"}");return 0;}
