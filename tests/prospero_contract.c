/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Contract checker: runs PS5Steam's generated files through the pinned
 * prospero-win v0.2.0 parsers (third_party/prospero-win-parsers, LGPL-2.1+)
 * and prints what the runtime would read, as JSON. Host tests only. */
#include "pw_game_profile.h"
#include "pw_profile_catalog.h"
#include "pw_wine_launch.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static size_t load(const char *path,uint8_t *buffer,size_t capacity)
{
    FILE *f=fopen(path,"rb");if(!f){perror(path);exit(3);}
    size_t n=fread(buffer,1,capacity,f);fclose(f);return n;
}
static void js(const char *key,const char *value,int comma)
{
    printf("\"%s\":\"",key);
    for(const unsigned char *p=(const unsigned char *)value;*p;++p) {
        if(*p=='"'||*p=='\\') printf("\\%c",*p);
        else if(*p<0x20) printf("\\u%04x",*p);
        else putchar(*p);
    }
    printf("\"%s",comma?",":"");
}
static void input_json(const PwGameInput *in)
{
    printf("\"input\":{\"mode\":%d,\"mouse\":%d,\"mouse_speed\":%u,\"set\":%u,",(int)in->mode,(int)in->mouse,in->mouse_speed,in->set);
    js("preset",in->preset,1);
    printf("\"bindings\":[");
    for(int i=0;i<PW_GAME_BUTTON_COUNT;++i) printf("%s[%u,%u,%u]",i?",":"",in->bindings[i].mask,in->bindings[i].kind,in->bindings[i].code);
    printf("]}");
}
int main(int argc,char **argv)
{
    static uint8_t buffer[PW_APP_PROFILE_MAX_BYTES*4];
    if(argc<3) return 2;
    if(!strcmp(argv[1],"profile")) {
        size_t n=load(argv[2],buffer,sizeof(buffer));
        PwGameProfile p;int status=pw_game_profile_parse(buffer,n,&p);
        printf("{\"status\":%d",status);
        if(status==PW_OK) {
            char dll[512];int eff=pw_app_profile_effective_dll_overrides(&p.app,dll,sizeof(dll));
            printf(",");js("id",p.app.id,1);js("name",p.app.name,1);js("executable",p.app.executable,1);
            js("working_directory",p.app.working_directory,1);js("arguments",p.app.arguments,1);
            js("dll_overrides",p.app.dll_overrides,1);js("effective_dll",eff==PW_OK?dll:"<error>",1);
            js("prefix",p.app.prefix,1);js("runtime",p.app.runtime,1);
            printf("\"architecture\":%d,\"graphics\":%d,\"width\":%u,\"height\":%u,\"scaling\":%d,\"view\":%d,\"show_fps\":%d,",
                   (int)p.app.architecture,(int)p.app.graphics,p.display.width,p.display.height,(int)p.display.scaling,
                   (int)p.display.view,p.display.show_fps);
            printf("\"cpu\":%d,\"thread_scheduling\":%d,\"shared_input\":%d,\"fast_clock\":%d,",(int)p.runtime.cpu,
                   p.runtime.thread_scheduling,p.runtime.shared_input,p.runtime.fast_clock);
            /* [debug] env lines and the whole environment the title derives (debug + runtime + CPU + graphics). */
            printf("\"env\":[");
            for(size_t i=0;i<p.debug_env_count;++i){printf("%s{",i?",":"");js("name",p.debug_env[i].name,1);js("value",p.debug_env[i].value,0);printf("}");}
            PwGameEnv all[PW_GAME_DEBUG_ENV_MAX+PW_GAME_RUNTIME_ENV_MAX+PW_GAME_CPU_ENV_MAX+PW_GAME_GRAPHICS_ENV_MAX];size_t total=0;
            total+=pw_game_debug_env(&p,all+total);total+=pw_game_runtime_env(&p.runtime,all+total);
            total+=pw_game_cpu_env(&p,all+total);total+=pw_game_graphics_env(&p,all+total);
            printf("],\"title_env\":[");
            for(size_t i=0;i<total;++i){printf("%s\"%s=%s\"",i?",":"",all[i].name,all[i].value);}
            printf("],");js("winedebug",p.winedebug,1);   /* [debug] winedebug: the title's WINEDEBUG for this game ("" = its own) */
            /* What the title applies: preset (from argv[3] dir) then the profile's own lines. */
            PwGameInput effective;pw_game_input_init(&effective);int preset_status=PW_OK;
            if(p.input.preset[0]&&argc>=4) {
                char path[1024];snprintf(path,sizeof(path),"%s/%s.input",argv[3],p.input.preset);
                FILE *f=fopen(path,"rb");
                if(f){static uint8_t b2[PW_APP_PROFILE_MAX_BYTES*2];size_t m=fread(b2,1,sizeof(b2),f);fclose(f);preset_status=pw_game_input_parse(b2,m,&effective);}
                else preset_status=PW_ERR_NOT_FOUND;
            }
            pw_game_input_overlay(&effective,&p.input);pw_game_input_default_mode(&effective);
            printf("\"preset_status\":%d,",preset_status);
            input_json(&effective);
            /* argv the launch would carry, through the title's own parser */
            PwWineApp app={p.app.id,p.app.name,"",p.app.executable};
            char word[96];snprintf(word,sizeof(word),"profile=%s",p.app.id);
            char *words[]={"",word,"session=00000000-0000-4000-8000-000000000000","return=PPSA99587","exit=1",NULL};
            PwWineLaunch launch;pw_wine_launch_parse(5,words,&app,1,&launch);
            const char *split[64];char storage[1024];
            int count=pw_wine_launch_split(p.app.arguments,storage,sizeof(storage),split,64);
            char host[1024];int hostdir=pw_wine_launch_host_dir("/data/prospero-win/prefixes/x",p.app.working_directory,host,sizeof(host));
            printf(",\"launch_mode\":%d,\"launch_refused\":%u,",(int)launch.mode,launch.refused);
            js("launch_executable",launch.executable,1);
            printf("\"argument_words\":%d,\"hostdir_status\":%d,",count,hostdir);js("hostdir",hostdir?"":host,0);
        }
        printf("}\n");return 0;
    }
    if(!strcmp(argv[1],"input")) {
        size_t n=load(argv[2],buffer,sizeof(buffer));
        PwGameInput in;pw_game_input_init(&in);int status=pw_game_input_parse(buffer,n,&in);
        printf("{\"status\":%d,",status);input_json(&in);printf("}\n");return 0;
    }
    if(!strcmp(argv[1],"catalog")) {
        size_t n=load(argv[2],buffer,sizeof(buffer));
        PwProfileCatalog c;int status=pw_profile_catalog_parse(buffer,n,&c);
        printf("{\"status\":%d,\"names\":[",status);
        for(uint32_t i=0;status==PW_OK&&i<c.count;++i) printf("%s\"%s\"",i?",":"",c.names[i]);
        printf("]}\n");return 0;
    }
    return 2;
}
