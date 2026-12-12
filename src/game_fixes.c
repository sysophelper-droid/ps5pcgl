/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Per-game fixes from Proton's community knowledge (protonfixes data table) | Poprawki gier z wiedzy społeczności Protona (tabela danych protonfixes) */
#include "game_fixes.h"
#include "game_id.h"
#include "prospero_env.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "game_fixes_data.h"

static const GameFixGame *fix_games=game_fixes_games;
static unsigned fix_game_count=GAME_FIXES_DATA_GAMES;
static const GameFix *fix_rows=game_fixes_rows;
#ifdef GAME_FIXES_TEST
void game_fixes_table_for_test(const GameFixGame *games,unsigned game_count,const GameFix *rows)
{
    if(games&&rows){fix_games=games;fix_game_count=game_count;fix_rows=rows;}
    else{fix_games=game_fixes_games;fix_game_count=GAME_FIXES_DATA_GAMES;fix_rows=game_fixes_rows;}
}
#endif

/* <0, 0, >0 as key sorts before, with, after the game (provider, number, Epic appName). */
static int key_order(const GameFixKey *k,const GameFixGame *g)
{
    if(k->provider!=g->provider) return k->provider<g->provider?-1:1;
    if(k->number!=g->number) return k->number<g->number?-1:1;
    if(k->provider!=PROVIDER_EPIC) return 0;
    return strcmp(k->name,g->name?g->name:"");
}
static int epic_name_ok(const char *s)
{
    size_t n=0;
    if(!s) return 0;
    for(;s[n];++n){char c=s[n];if(n>=GAME_FIXES_EPIC_NAME||!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='.'||c=='_'||c=='-'))return 0;}
    return n>0;
}
unsigned game_fixes_find(const GameFixKey *key,const GameFix **rows)
{
    if(rows)*rows=NULL;
    if(!key||!rows) return 0;
    GameFixKey k=*key;
    if(k.provider==PROVIDER_STEAM){if(!game_id_steam_appid((uint32_t)k.number)||k.number>GAME_ID_LOCAL_MAX)return 0;k.name=NULL;}
    else if(k.provider==PROVIDER_GOG){if(!k.number||k.number>0xffffffffu)return 0;k.name=NULL;}
    else if(k.provider==PROVIDER_EPIC){if(!epic_name_ok(k.name))return 0;k.number=0;}
    else return 0;
    unsigned lo=0,hi=fix_game_count;
    while(lo<hi){
        unsigned mid=lo+(hi-lo)/2;int c=key_order(&k,&fix_games[mid]);
        if(!c){const GameFixGame *g=&fix_games[mid];
               if(!g->count||g->count>GAME_FIXES_PER_GAME) return 0;
               *rows=&fix_rows[g->first];return g->count;}
        if(c<0) hi=mid; else lo=mid+1;
    }
    return 0;
}
int game_fixes_off(const char *entry){return entry&&!strcmp(entry,GAME_FIXES_OFF_ENTRY);}

static int env_has(const RuntimeLaunchSpec *s,const char *name,size_t n)
{
    for(unsigned i=0;i<s->env_count&&i<RUNTIME_ENV_MAX;++i) if(!strncmp(s->env[i],name,n)&&s->env[i][n]=='=') return 1;
    return 0;
}
static int prefixed(const char *s,const char *p){return !strncmp(s,p,strlen(p));}
/* The env line acts on the graphics of the launch (AUTO: the title decides, any may). */
static int env_relevant(const char *name,uint8_t graphics,uint32_t caps)
{
    if(prefixed(name,"VKD3D_")) return (caps&RUNTIME_CAP_VKD3D_ENV)&&(graphics==RUNTIME_GFX_D3D12||graphics==RUNTIME_GFX_AUTO);
    if(prefixed(name,"DXVK_")) return graphics==RUNTIME_GFX_DXVK||graphics==RUNTIME_GFX_D3D12||graphics==RUNTIME_GFX_AUTO;
    if(prefixed(name,"MESA_")||prefixed(name,"GALLIUM_")||prefixed(name,"ZINK_"))
        return graphics==RUNTIME_GFX_OPENGL||graphics==RUNTIME_GFX_WINED3D||graphics==RUNTIME_GFX_AUTO;
    return prefixed(name,"PW_")||prefixed(name,"RADV_")||prefixed(name,"VK_");   /* LC_ALL, WINE_D3D_CONFIG: never from the table */
}
/* The words of one row appended to words ('\n' between rows): 0, -1 no room (words unchanged). */
static int add_words(char *words,size_t capacity,const char *add)
{
    size_t n=strlen(words),k=strlen(add);
    if(!k) return 0;
    if(n+(n?1:0)+k>=capacity||n+(n?1:0)+k>GAME_FIXES_ARGS_MAX) return -1;
    if(n) words[n++]='\n';
    memcpy(words+n,add,k+1);
    return 0;
}
unsigned game_fixes_spec(const GameFix *rows,unsigned count,const GameFixContext *c,RuntimeLaunchSpec *s)
{
    unsigned bits=0,env_rows=0;
    if(!rows||!count||!c||!s||count>GAME_FIXES_PER_GAME) return 0;
    bits|=GAME_FIXES_FOUND;
    for(unsigned i=0;i<count;++i) {
        const GameFix *f=&rows[i];
        if(!f->key||!f->name||!f->value) continue;
        if(f->kind==GAME_FIX_ENV) {
            char line[RUNTIME_ENV_SIZE];size_t n=strlen(f->key);
            if(++env_rows>GAME_FIXES_ENV_PER_GAME||!n||n>=PROSPERO_ENV_NAME) continue;
            if(!env_relevant(f->key,s->graphics,c->caps)) continue;
            if(env_has(s,f->key,n)||(c->skip_dxvk&&prefixed(f->key,"DXVK_"))){bits|=GAME_FIXES_YIELDED;continue;}
            int w=snprintf(line,sizeof(line),"%s=%s",f->key,f->value);
            if(w<0||(size_t)w>=sizeof(line)||prospero_env_check(line,s->show_fps)!=PROSPERO_ENV_OK) continue;
            if(s->env_count>=RUNTIME_ENV_MAX||s->env_count+1u+c->reserve>RUNTIME_ENV_MAX){bits|=GAME_FIXES_LEFT_OUT;continue;}
            memcpy(s->env[s->env_count++],line,(size_t)w+1);bits|=GAME_FIXES_ENV;
        } else if(f->kind==GAME_FIX_DLL) {
            const char *dll=f->key[0]=='*'?f->key+1:f->key;
            if(!dll[0]) continue;
            /* Wine's own ddraw chosen by the player: the generator writes ddraw=b over any ddraw entry - so does this. */
            if(s->ddraw_builtin&&!strcasecmp(dll,"ddraw")){bits|=GAME_FIXES_YIELDED;continue;}
            /* Native only: without that DLL the game would not start - the row is for a copy the game or a redistributable has. */
            if(!strcmp(f->value,"n")&&!(c->present&&c->present(c->context,dll)==1)){bits|=GAME_FIXES_ABSENT;continue;}
            char text[sizeof(s->extra_dll_overrides)];
            memcpy(text,s->extra_dll_overrides,sizeof(text));text[sizeof(text)-1]=0;
            if(runtime_dll_overrides_set(text,sizeof(text),f->key,f->value)||strlen(text)>GAME_FIXES_DLL_ROOM){bits|=GAME_FIXES_LEFT_OUT;continue;}
            memcpy(s->extra_dll_overrides,text,sizeof(text));bits|=GAME_FIXES_DLL;
        }
    }
    return bits;
}
unsigned game_fixes_words(const GameFix *rows,unsigned count,const GameFixContext *c,char *words,size_t capacity)
{
    unsigned bits=0;
    if(words&&capacity) words[0]=0;
    if(!rows||!count||!c||!words||!capacity||count>GAME_FIXES_PER_GAME) return 0;
    bits|=GAME_FIXES_FOUND;
    for(unsigned i=0;i<count;++i) {
        const GameFix *f=&rows[i];
        if(f->kind!=GAME_FIX_ARGS||!f->value||!f->value[0]||strchr(f->value,'\n')) continue;
        if(c->skip_args){bits|=GAME_FIXES_YIELDED;continue;}
        if(add_words(words,capacity,f->value)) bits|=GAME_FIXES_LEFT_OUT; else bits|=GAME_FIXES_ARGS;
    }
    return bits;
}
unsigned game_fixes_prefix(const GameFix *rows,unsigned count,const char *prefix_dir)
{
    RuntimeRegValue user[GAME_FIXES_PER_GAME],sys[GAME_FIXES_PER_GAME];unsigned nu=0,ns=0,bits=0;int error=0;
    if(!rows||!count||count>GAME_FIXES_PER_GAME||!prefix_dir||prefix_dir[0]!='/') return 0;
    for(unsigned i=0;i<count;++i) {
        const GameFix *f=&rows[i];
        if((f->kind!=GAME_FIX_REG_USER&&f->kind!=GAME_FIX_REG_SYSTEM)||!f->key||!f->key[0]||!f->name||!f->value) continue;
        RuntimeRegValue v={f->key,f->name[0]?f->name:NULL,f->name[0]?f->value:NULL};
        if(f->kind==GAME_FIX_REG_USER) user[nu++]=v; else sys[ns++]=v;
    }
    if(nu){if(runtime_prefix_reg_set(prefix_dir,"user.reg",user,nu)<0){bits|=GAME_FIXES_FAILED;error=errno;}else bits|=GAME_FIXES_REGISTRY;}
    if(ns){if(runtime_prefix_reg_set(prefix_dir,"system.reg",sys,ns)<0){bits|=GAME_FIXES_FAILED;error=errno;}else bits|=GAME_FIXES_REGISTRY;}
    if(bits&GAME_FIXES_FAILED) errno=error;
    return bits;
}
