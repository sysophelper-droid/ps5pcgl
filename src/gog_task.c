/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(gog): Read the primary GOG play task | Odczyt głównego zadania startowego GOG */
#include "gog_install.h"
#include "gog_json.h"
#include "storage_targets.h"
#include <stdio.h>
#include <string.h>

static int rel_path(const char *in,char *out,size_t cap){
    while(*in=='\\'||*in=='/')++in;if(in[0]=='.'&&(in[1]=='\\'||in[1]=='/'))in+=2;size_t n=strlen(in);if(n>=cap)return -1;
    for(size_t i=0;i<=n;++i)out[i]=in[i]=='\\'?'/':in[i];while(n&&out[n-1]=='/')out[--n]=0;
    return !n||storage_relative_path_check(out)?-1:0;
}
int gog_parse_info(const char *json,size_t size,GogTask *t){
    if(!t)return -1;memset(t,0,sizeof(*t));if(!json||!size||size>GOG_INFO_FILE_MAX)return -1;
    int oom=0;cJSON *root=gog_json_parse(json,size,&oom);if(!cJSON_IsObject(root)){cJSON_Delete(root);return -1;}
    const cJSON *tasks=cJSON_GetObjectItemCaseSensitive(root,"playTasks"),*x,*pick=NULL;int rule=0,game_task=0;
    /* A primary "launcher" task with a separate "game" task (A.D. 2044: AD2044Start.exe asks for administrator rights and
     * would start ad2044.exe as a second process, which the runtime cannot): the game task wins (PS5 trial 2026-10-29). */
    cJSON_ArrayForEach(x,tasks){const cJSON *type=cJSON_GetObjectItemCaseSensitive(x,"type"),*cat=cJSON_GetObjectItemCaseSensitive(x,"category");
        if(cJSON_IsString(type)&&!strcmp(type->valuestring,"FileTask")&&cJSON_IsString(cJSON_GetObjectItemCaseSensitive(x,"path"))&&cJSON_IsString(cat)&&
           !strcmp(cat->valuestring,"game")&&!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x,"isHidden")))game_task=1;}
    for(int r=1;r<=3&&!pick;++r)cJSON_ArrayForEach(x,tasks){
        const cJSON *type=cJSON_GetObjectItemCaseSensitive(x,"type"),*cat=cJSON_GetObjectItemCaseSensitive(x,"category"),*path=cJSON_GetObjectItemCaseSensitive(x,"path");
        if(!cJSON_IsString(type)||strcmp(type->valuestring,"FileTask")||!cJSON_IsString(path))continue;
        int launcher=cJSON_IsString(cat)&&!strcmp(cat->valuestring,"launcher");
        int ok=r==1?cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x,"isPrimary"))&&!(launcher&&game_task):r==2?cJSON_IsString(cat)&&!strcmp(cat->valuestring,"game")&&!cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(x,"isHidden")):1;
        if(ok){pick=x;rule=r;break;}}
    {const cJSON *game=cJSON_GetObjectItemCaseSensitive(root,"gameId"),*base=cJSON_GetObjectItemCaseSensitive(root,"rootGameId"),
        *dep=cJSON_GetObjectItemCaseSensitive(root,"dependsOn");char g[32]="",b[32]="";
     if(cJSON_IsString(game))snprintf(g,sizeof(g),"%s",game->valuestring);else if(cJSON_IsNumber(game))snprintf(g,sizeof(g),"%.0f",game->valuedouble);
     if(cJSON_IsString(base))snprintf(b,sizeof(b),"%s",base->valuestring);else if(cJSON_IsNumber(base))snprintf(b,sizeof(b),"%.0f",base->valuedouble);
     int depends=(cJSON_IsString(dep)&&dep->valuestring[0])||(cJSON_IsArray(dep)&&cJSON_GetArraySize(dep)>0);
     t->root=depends||(b[0]&&strcmp(g,b))?0:b[0]?2:1;}
    if(pick){const cJSON *path=cJSON_GetObjectItemCaseSensitive(pick,"path"),*wd=cJSON_GetObjectItemCaseSensitive(pick,"workingDir"),*args=cJSON_GetObjectItemCaseSensitive(pick,"arguments");
        if(!rel_path(path->valuestring,t->path,sizeof(t->path))){t->found=1;t->rule=rule;
            if(cJSON_IsString(wd)&&wd->valuestring[0]&&rel_path(wd->valuestring,t->working_dir,sizeof(t->working_dir)))t->working_dir[0]=0;
            if(cJSON_IsString(args)&&args->valuestring[0]){if(gog_launch_text_ok(args->valuestring,sizeof(t->arguments)))snprintf(t->arguments,sizeof(t->arguments),"%s",args->valuestring);else t->args_dropped=1;}}}
    cJSON_Delete(root);return 0;
}
