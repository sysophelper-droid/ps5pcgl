/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GAME_ID_H
#define PS5PCGL_GAME_ID_H
/* Game identity across providers (docs/research/DESIGN_H.md 1.2): a uint32_t whose top 4 bits name the
 * provider and the low 28 bits its local number. Steam is provider 0, so every Steam AppID (< 2^28) is its
 * own game id and every existing file, cache, profile and tile keeps its name. Epic/GOG/local numbers come
 * from a per-provider registry (never reused). Header-only: no link dependency for store modules. */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
enum {PROVIDER_STEAM=0,PROVIDER_EPIC=1,PROVIDER_GOG=2,PROVIDER_LOCAL=3,PROVIDER_COUNT};
#define GAME_ID_PROVIDER(id) ((uint32_t)(id)>>28)
#define GAME_ID_LOCAL(id) ((uint32_t)(id)&0x0fffffffu)
#define GAME_ID(p,local) (((uint32_t)(p)<<28)|((uint32_t)(local)&0x0fffffffu))
#define GAME_ID_LOCAL_MAX 0x0fffffffu
#define GAME_ID_IS_STEAM(id) (GAME_ID_PROVIDER(id)==PROVIDER_STEAM)
/* Longest "<key>-<local>" stem ("local-268435455"). */
#define GAME_ID_STEM_MAX 16
/* Provider key used in paths, file names and tile URIs ("steam", "epic", "gog", "local"); NULL unknown. */
static inline const char *game_id_provider_key(unsigned provider){
    static const char *const keys[PROVIDER_COUNT]={"steam","epic","gog","local"};return provider<PROVIDER_COUNT?keys[provider]:NULL;}
/* 1: a known provider and a non-zero local number. */
static inline int game_id_valid(uint32_t id){return GAME_ID_PROVIDER(id)<PROVIDER_COUNT&&GAME_ID_LOCAL(id)!=0;}
/* A Steam AppID usable as a game id (non-zero, below 2^28); larger AppIDs are rejected explicitly. */
static inline int game_id_steam_appid(uint32_t appid){return appid&&appid<=GAME_ID_LOCAL_MAX;}
/* "<key>-<local>" (steam-440, epic-7): stem of game folders, profiles and prefixes. Length, or -1 (invalid id / small buffer). */
static inline int game_id_stem(uint32_t id,char *out,size_t capacity){
    if(!out||!capacity)return -1;out[0]=0;if(!game_id_valid(id))return -1;
    int n=snprintf(out,capacity,"%s-%u",game_id_provider_key(GAME_ID_PROVIDER(id)),(unsigned)GAME_ID_LOCAL(id));
    if(n<0||(size_t)n>=capacity){out[0]=0;return -1;}return n;}
/* Parses a leading "<key>-<digits>" stem (no leading zero, local 1..2^28-1). Returns the stem length and *id,
 * or 0 when name does not start with a valid stem. The caller checks what follows (".bin", end, ...). */
static inline size_t game_id_parse_stem(const char *name,uint32_t *id){
    if(!name)return 0;
    for(unsigned p=0;p<PROVIDER_COUNT;++p){
        const char *key=game_id_provider_key(p);size_t k=strlen(key);
        if(strncmp(name,key,k)||name[k]!='-')continue;
        const char *d=name+k+1;if(*d<'1'||*d>'9')return 0;
        uint64_t v=0;size_t n=0;while(d[n]>='0'&&d[n]<='9'){v=v*10+(uint64_t)(d[n]-'0');if(v>GAME_ID_LOCAL_MAX)return 0;++n;}
        if(id)*id=GAME_ID(p,(uint32_t)v);return k+1+n;
    }
    return 0;
}
#endif
