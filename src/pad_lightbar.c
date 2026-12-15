/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(platform): DualSense light bar in the colour of the focused game's cover (colour, cache, rate limit) | Pasek świetlny DualSense w kolorze okładki wybranej gry (kolor, pamięć, limit zapisów) */
/* docs/LIGHT_BAR.md. No names, AppIDs or colours are logged (the caller emits only fixed codes and SCE results). */
#include "pad_lightbar.h"
#include <string.h>

enum { BINS = 24, DARK = 40, LIGHT = 215, GREY = 50 };   /* hue bins of 15 degrees; value / min channel / saturation thresholds (0..255) */

void lightbar_init(LightBar *lb){if(!lb)return;memset(lb,0,sizeof(*lb));lb->handle=-1;lb->shown=LIGHTBAR_NONE;}
int lightbar_active(const LightBarState *s){return s&&s->enabled&&s->prefs_known&&!s->launching&&!s->background&&s->menu;}
/* the launch states a game start passes through, in this order, and the ones after it (the app menu again) */
_Static_assert(UI_LAUNCH_IDLE<UI_LAUNCH_PREFLIGHT&&UI_LAUNCH_PREFLIGHT+1==UI_LAUNCH_CLOUD&&UI_LAUNCH_CLOUD+1==UI_LAUNCH_STARTING&&
               UI_LAUNCH_STARTING+1==UI_LAUNCH_WAITING&&UI_LAUNCH_WAITING+1==UI_LAUNCH_FAILED&&UI_LAUNCH_FAILED+1==UI_LAUNCH_RESULT,
               "light bar: a new UI_LAUNCH_* state must be classified in lightbar_launching");
int lightbar_launching(int st){return st>=UI_LAUNCH_PREFLIGHT&&st<=UI_LAUNCH_WAITING;}
LightBarState lightbar_state(const UiModel *m,int menu,int background){
    LightBarState s;memset(&s,0,sizeof(s));if(!m)return s;
    s.enabled=!(m->prefs.ext_flags&UI_EXT_LIGHTBAR_OFF);s.prefs_known=m->prefs.state!=UI_PREFS_LOADING;
    s.launching=lightbar_launching(m->launch.state);s.background=background!=0;s.menu=menu!=0;return s;
}

static unsigned hue_of(int r,int g,int b,int max,int min){   /* 0..359 */
    int d=max-min,h;if(!d)return 0;
    if(max==r)h=60*(g-b)/d;else if(max==g)h=120+60*(b-r)/d;else h=240+60*(r-g)/d;
    return (unsigned)(h<0?h+360:h)%360u;
}
static uint32_t from_hsv(unsigned h,unsigned s,unsigned v){   /* h 0..359, s and v 0..255 */
    unsigned region=h/60u,rem=(h%60u)*255u/60u,p=v*(255u-s)/255u,q=v*(255u-s*rem/255u)/255u,t=v*(255u-s*(255u-rem)/255u)/255u,r,g,b;
    switch(region){case 0:r=v;g=t;b=p;break;case 1:r=q;g=v;b=p;break;case 2:r=p;g=v;b=t;break;case 3:r=p;g=q;b=v;break;case 4:r=t;g=p;b=v;break;default:r=v;g=p;b=q;}
    return (r&255u)<<16|(g&255u)<<8|(b&255u);
}
int lightbar_cover_color(const uint32_t *pixels,uint32_t w,uint32_t h,uint32_t stride,uint32_t *rgb){
    if(rgb)*rgb=LIGHTBAR_NONE;
    if(!pixels||!rgb||!w||!h||w>LIGHTBAR_SIDE_MAX||h>LIGHTBAR_SIDE_MAX||stride<w*4u||stride%4u)return -1;
    uint64_t weight[BINS]={0},sum[BINS][3];memset(sum,0,sizeof(sum));
    uint32_t sx=w>LIGHTBAR_GRID?w/LIGHTBAR_GRID:1u,sy=h>LIGHTBAR_GRID?h/LIGHTBAR_GRID:1u,samples=0,colourful=0;
    for(uint32_t y=sy/2u;y<h;y+=sy)for(uint32_t x=sx/2u;x<w;x+=sx){
        uint32_t p=pixels[(size_t)y*(stride/4u)+x];int r=(int)(p>>16&255u),g=(int)(p>>8&255u),b=(int)(p&255u);
        int max=r>g?(r>b?r:b):(g>b?g:b),min=r<g?(r<b?r:b):(g<b?g:b);++samples;
        if(max<DARK||min>LIGHT)continue;   /* near black, near white */
        int s=(max-min)*255/max;if(s<GREY)continue;
        unsigned bin=hue_of(r,g,b,max,min)*BINS/360u;uint64_t wgt=(uint64_t)s*(uint64_t)max;   /* vivid and bright counts more */
        weight[bin]+=wgt;sum[bin][0]+=wgt*(uint64_t)r;sum[bin][1]+=wgt*(uint64_t)g;sum[bin][2]+=wgt*(uint64_t)b;++colourful;
    }
    /* too few colourful samples (a grey or black-and-white cover): no colour of ours */
    if(!samples||colourful*50u<samples)return -1;
    unsigned best=0;uint64_t best_score=0;
    for(unsigned i=0;i<BINS;++i){uint64_t score=2u*weight[i]+weight[(i+BINS-1u)%BINS]+weight[(i+1u)%BINS];if(score>best_score){best_score=score;best=i;}}
    uint64_t tw=0,tr=0,tg=0,tb=0;
    for(unsigned k=0;k<3u;++k){unsigned i=(best+BINS-1u+k)%BINS;tw+=weight[i];tr+=sum[i][0];tg+=sum[i][1];tb+=sum[i][2];}
    if(!tw)return -1;
    int r=(int)(tr/tw),g=(int)(tg/tw),b=(int)(tb/tw),max=r>g?(r>b?r:b):(g>b?g:b),min=r<g?(r<b?r:b):(g<b?g:b);
    if(max<=0)return -1;
    unsigned s=(unsigned)((max-min)*255/max);s=s*2u+60u;if(s>255u)s=255u;   /* saturation boost: an LED washes pale colours out */
    *rgb=from_hsv(hue_of(r,g,b,max,min),s,255u);   /* full brightness: the hue is what tells covers apart */
    return 0;
}
int lightbar_lookup(LightBar *lb,uint32_t appid,uint32_t texture,const uint32_t *pixels,uint32_t w,uint32_t h,uint32_t stride,uint32_t *rgb){
    if(rgb)*rgb=LIGHTBAR_NONE;
    if(!lb||!rgb||!appid||!texture)return -1;
    unsigned oldest=0;
    for(unsigned i=0;i<LIGHTBAR_CACHE;++i){
        LightBarEntry *e=&lb->cache[i];
        if(e->appid==appid&&e->texture==texture){e->used=++lb->clock;*rgb=e->rgb;return e->rgb==LIGHTBAR_NONE?-1:0;}
        if(e->used<lb->cache[oldest].used)oldest=i;
    }
    if(!pixels)return -1;   /* not decoded (yet): nothing remembered */
    uint32_t c=LIGHTBAR_NONE;(void)lightbar_cover_color(pixels,w,h,stride,&c);++lb->computed;
    LightBarEntry *e=&lb->cache[oldest];e->appid=appid;e->texture=texture;e->rgb=c;e->used=++lb->clock;   /* "no colour" is remembered too */
    *rgb=c;return c==LIGHTBAR_NONE?-1:0;
}
static int restore_now(LightBar *lb,const LightBarOps *ops,uint64_t now){
    int rc=ops&&ops->reset?ops->reset(ops->context):-1;lb->last_write=now;
    if(rc){++lb->failures;lb->last_error=rc;lb->retry_at=now+LIGHTBAR_RETRY_MS;return 1;}   /* custom stays: tried again */
    ++lb->restores;lb->custom=0;lb->shown=LIGHTBAR_NONE;lb->retry_at=0;return 1;
}
int lightbar_step(LightBar *lb,uint32_t want,int handle,uint64_t now,const LightBarOps *ops,int urgent){
    if(!lb)return 0;
    if(handle!=lb->handle){lb->handle=handle;lb->shown=LIGHTBAR_NONE;lb->custom=0;lb->retry_at=0;lb->last_write=0;}   /* a new pad: system colour */
    if(handle<0)return 0;
    if(want==LIGHTBAR_NONE){
        if(!lb->custom||(!urgent&&lb->retry_at&&now<lb->retry_at))return 0;   /* before a game: every frame until it works */
        return restore_now(lb,ops,now);   /* never rate limited: before a game, in the background */
    }
    want&=0xffffffu;
    if(lb->custom&&lb->shown==want)return 0;
    if((lb->last_write&&now-lb->last_write<LIGHTBAR_WRITE_MS)||(lb->retry_at&&now<lb->retry_at))return 0;
    int rc=ops&&ops->set?ops->set(ops->context,want):-1;lb->last_write=now?now:1u;lb->custom=1;   /* even a failed write may have reached the pad */
    if(rc){++lb->failures;lb->last_error=rc;lb->shown=LIGHTBAR_NONE;lb->retry_at=now+LIGHTBAR_RETRY_MS;return 1;}
    ++lb->writes;lb->shown=want;lb->retry_at=0;return 1;
}
void lightbar_restore(LightBar *lb,const LightBarOps *ops){
    if(!lb||!lb->custom||lb->handle<0)return;
    (void)restore_now(lb,ops,lb->last_write);
}
