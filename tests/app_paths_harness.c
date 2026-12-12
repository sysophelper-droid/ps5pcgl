/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/app_paths.c (compiled with -DAPP_PATHS_TEST, ASan/UBSan). */
#include "app_paths.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned events;
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;++events;}

static void report(int rc,int error,const AppPathsReport *r)
{
    MemoryStats m;memory_stats(&m);
    printf("{\"rc\":%d,\"errno\":%d,\"result\":%d,\"error\":%d,\"files\":%u,\"directories\":%u,\"skipped\":%u,\"reused\":%u,"
           "\"bytes\":%llu,\"cleanup_pending\":%d,\"legacy_unreadable\":%d,\"root\":\"%s\",\"kind\":%d,\"managed_end\":%llu}\n",
           rc,error,r->result,r->error,r->files,r->directories,r->skipped,r->reused,(unsigned long long)r->bytes,
           r->cleanup_pending,r->legacy_unreadable,app_paths_private_root(),app_paths_root_kind(),(unsigned long long)m.current);
}
static void rebrand_report(int rc,int error,const AppRebrandReport *b)
{
    MemoryStats m;memory_stats(&m);
    printf("{\"rc\":%d,\"errno\":%d,\"state\":%d,\"runtime\":%d,\"error\":%d,\"profiles\":%u,\"registries\":%u,\"skipped\":%u,\"managed_end\":%llu}\n",
           rc,error,b->state,b->runtime,b->error,b->profiles,b->registries,b->skipped,(unsigned long long)m.current);
}
int main(int argc,char **argv)
{
    if(argc<2) return 2;
    const char *cmd=argv[1];
    if(!strcmp(cmd,"pw")&&argc>=6){
        app_paths_set_roots_for_test(argv[2],argv[3],NULL,argv[4],NULL);
        if(app_paths_init(1,NULL)<0)return 3;
        app_paths_fail_at_for_test((unsigned)atoi(argv[5]),EIO);
        int rc=app_paths_select_runtime(argc>6?NULL:"0.2.0-ps5steam.34"),error=errno;
        char path[APP_PATHS_MAX];int blocked=app_paths_build(APP_PATH_PW_PREFIX,220,NULL,path,sizeof(path));
        MemoryStats m;memory_stats(&m);
        printf("{\"rc\":%d,\"errno\":%d,\"blocked\":%d,\"prefix\":\"%s\",\"managed_end\":%llu}\n",
               rc,rc<0?error:0,blocked,path,(unsigned long long)m.current);
        return 0;
    }
    if(!strcmp(cmd,"migrate")&&argc>=4) {
        /* migrate <legacy> <data> [fail_at errno] [space_bytes|-] */
        app_paths_set_roots_for_test(argv[2],argv[3],NULL,NULL,NULL);
        if(argc>=6) app_paths_fail_at_for_test((unsigned)strtoul(argv[4],NULL,10),atoi(argv[5]));
        if(argc>=7&&strcmp(argv[6],"-")) app_paths_free_bytes_for_test(1,strtoull(argv[6],NULL,10));
        AppPathsReport r;errno=0;
        int rc=app_paths_migrate(argv[2],argv[3],&r);int error=errno;
        report(rc,rc?error:0,&r);return 0;
    }
    if(!strcmp(cmd,"init")&&argc>=5) {
        /* init <granted> <legacy> <data> [fail_at errno] */
        app_paths_set_roots_for_test(argv[3],argv[4],NULL,NULL,NULL);
        if(argc>=7) app_paths_fail_at_for_test((unsigned)strtoul(argv[5],NULL,10),atoi(argv[6]));
        AppPathsReport r;
        int rc=app_paths_init(atoi(argv[2]),&r);
        report(rc,0,&r);return 0;
    }
    if(!strcmp(cmd,"rebrand")&&argc>=5) {
        /* rebrand <old> <new> <prospero> [fail_at errno] */
        app_paths_set_roots_for_test(NULL,NULL,NULL,argv[4],NULL);
        if(argc>=7) app_paths_fail_at_for_test((unsigned)strtoul(argv[5],NULL,10),atoi(argv[6]));
        AppRebrandReport b;errno=0;int rc=app_paths_rebrand(argv[2],argv[3],&b);int error=errno;
        rebrand_report(rc,rc?error:0,&b);return 0;
    }
    if(!strcmp(cmd,"rebrand-mount")&&argc>=4) {
        /* rebrand-mount <mount> <prospero> [fail_at errno] */
        app_paths_set_roots_for_test(NULL,NULL,NULL,argv[3],NULL);
        if(argc>=6) app_paths_fail_at_for_test((unsigned)strtoul(argv[4],NULL,10),atoi(argv[5]));
        AppRebrandReport b;errno=0;int rc=app_paths_rebrand_mount(argv[2],&b);int error=errno;
        char games[APP_PATHS_MAX];if(app_paths_games_dir(argv[2],games,sizeof(games))) strcpy(games,"<error>");
        MemoryStats m;memory_stats(&m);
        printf("{\"rc\":%d,\"errno\":%d,\"state\":%d,\"profiles\":%u,\"registries\":%u,\"games\":\"%s\",\"managed_end\":%llu}\n",
               rc,rc?error:0,b.state,b.profiles,b.registries,games,(unsigned long long)m.current);
        return 0;
    }
    if(!strcmp(cmd,"games-dir")&&argc>=3) {
        char games[APP_PATHS_MAX];int rc=app_paths_games_dir(argv[2],games,sizeof(games));
        printf("{\"rc\":%d,\"games\":\"%s\"}\n",rc,rc?"":games);return 0;
    }
    if(!strcmp(cmd,"init-rebrand")&&argc>=7) {
        /* init-rebrand <granted> <legacy> <data> <old data> <prospero> [fail_at errno]: start-up with item 67 */
        app_paths_set_roots_for_test(argv[3],argv[4],NULL,argv[6],NULL);
        app_paths_set_old_root_for_test(argv[5]);
        if(argc>=9) app_paths_fail_at_for_test((unsigned)strtoul(argv[7],NULL,10),atoi(argv[8]));
        AppPathsReport r;int rc=app_paths_init(atoi(argv[2]),&r);
        char runtime[APP_PATHS_MAX];if(app_paths_build(APP_PATH_RUNTIME,0,NULL,runtime,sizeof(runtime))) strcpy(runtime,"<error>");
        MemoryStats m;memory_stats(&m);
        printf("{\"rc\":%d,\"result\":%d,\"root\":\"%s\",\"kind\":%d,\"runtime_dir\":\"%s\",\"state\":%d,\"runtime\":%d,"
               "\"error\":%d,\"profiles\":%u,\"registries\":%u,\"managed_end\":%llu}\n",rc,r.result,app_paths_private_root(),
               app_paths_root_kind(),runtime,r.rebrand.state,r.rebrand.runtime,r.rebrand.error,r.rebrand.profiles,r.rebrand.registries,
               (unsigned long long)m.current);
        return 0;
    }
    if(!strcmp(cmd,"build")&&argc>=7) {
        /* build <legacy> <data> <homebrew> <prospero> <granted> */
        app_paths_set_roots_for_test(argv[2],argv[3],argv[4],argv[5],NULL);
        if(atoi(argv[6])) {AppPathsReport r;(void)app_paths_init(1,&r);}
        static const char *const names[APP_PATH_COUNT]={"private","game_profiles","game_profile","cloud","launch","runtime","template",
            "games","game","runtime_app","pw_profiles","pw_profile","pw_list","pw_input","pw_prefixes","pw_prefix","pw_logs","homebrew","gbe","local","pw_base","pw_redist","pw_state","runtime_private"};
        printf("{");
        for(int i=0;i<APP_PATH_COUNT;++i) {
            char out[APP_PATHS_MAX];const char *arg=i==APP_PATH_RUNTIME_PRIVATE?"0.2.0-ps5steam.34":i==APP_PATH_TEMPLATE?"0.2.0-ps5steam1":i==APP_PATH_GAMES||i==APP_PATH_GAME?"/mnt/usb0":NULL;
            int rc=app_paths_build((AppPath)i,220,arg,out,sizeof(out));
            printf("%s\"%s\":\"%s\"",i?",":"",names[i],rc?"<error>":out);
        }
        printf("}\n");return 0;
    }
    if(!strcmp(cmd,"build-errors")) {
        char out[APP_PATHS_MAX],small[8];
        assert(app_paths_build(APP_PATH_GAME,0,"/data",out,sizeof(out))==-1&&errno==EINVAL);
        assert(app_paths_build(APP_PATH_PW_PROFILE,0,NULL,out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_GAME,1,"/mnt/../etc",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_GAME,1,"relative",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_GAME,1,"/mnt/usb0/",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_GAME,1,"/mnt//usb0",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_GAME,1,"/MNT/usb0",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_TEMPLATE,0,"../x",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_TEMPLATE,0,"a/b",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_TEMPLATE,0,NULL,out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_RUNTIME_PRIVATE,0,"../escape",out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_RUNTIME_PRIVATE,0,"a+b",out,sizeof(out))==-1);
        char version[63];memset(version,'a',62);version[62]=0;
        assert(app_paths_build(APP_PATH_RUNTIME_PRIVATE,0,version,out,sizeof(out))==-1);
        version[61]=0;assert(!app_paths_build(APP_PATH_RUNTIME_PRIVATE,0,version,out,sizeof(out))&&app_paths_runtime_valid(out));
        assert(app_paths_build(APP_PATH_COUNT,0,NULL,out,sizeof(out))==-1);
        assert(app_paths_build(APP_PATH_PRIVATE_ROOT,0,NULL,small,sizeof(small))==-1&&errno==ENAMETOOLONG&&!small[0]);
        /* Item 65 (src/game_id.h): the top 4 bits name the provider. The largest Steam AppID keeps its old name;
         * 0xffffffff (provider 15) is no game id any more (intended change, docs/PROVIDERS.md). */
        assert(app_paths_build(APP_PATH_GAME,0x0fffffffu,"/data",out,sizeof(out))==0&&!strcmp(out,"/data/ps5pcgamelauncher/games/steam-268435455"));
        assert(app_paths_build(APP_PATH_GAME,4294967295u,"/data",out,sizeof(out))==-1&&errno==EINVAL&&!out[0]);
        assert(app_paths_build(APP_PATH_GAME,(1u<<28)|7u,"/data",out,sizeof(out))==0&&!strcmp(out,"/data/ps5pcgamelauncher/games/epic-7"));
        /* Item 67: the new root is private, the old /data root stays one (a session whose rename failed). */
        assert(app_paths_is_private_root("/data/ps5pcgamelauncher"));
        assert(app_paths_is_private_root("/data/ps5pcgamelauncher/cloud"));
        assert(!app_paths_is_private_root("/data/ps5pcgamelauncher-runtime"));
        assert(!app_paths_is_private_root("/data/ps5pcgamelauncher/a/b"));
        /* Stateless store exception. */
        assert(app_paths_is_private_root("/download0/ps5steam"));
        assert(app_paths_is_private_root("/data/ps5steam"));
        assert(app_paths_is_private_root("/data/ps5steam/launch"));
        assert(app_paths_is_private_root("/data/ps5steam/profiles"));
        assert(!app_paths_is_private_root("/data/ps5steam/"));
        assert(!app_paths_is_private_root("/data/ps5steam/../etc"));
        assert(!app_paths_is_private_root("/data/ps5steam/a/b"));
        assert(!app_paths_is_private_root("/data/ps5steam/.hidden"));
        assert(!app_paths_is_private_root("/data/ps5steamx"));
        assert(!app_paths_is_private_root("/data/ps5steam.migrating"));
        assert(!app_paths_is_private_root("/download0"));
        assert(!app_paths_is_private_root("/data/homebrew"));
        assert(!app_paths_is_private_root(NULL));
        assert(!app_paths_is_private_root(""));
        printf("{\"ok\":1}\n");return 0;
    }
    if(!strcmp(cmd,"app0")&&argc>=3) {
        char out[APP_PATHS_MAX];
        app_paths_set_roots_for_test(NULL,NULL,NULL,NULL,argv[2]);
        int rc=app_paths_app0(out,sizeof(out));
        printf("{\"rc\":%d,\"path\":\"%s\"}\n",rc,rc?"":out);return 0;
    }
    if(!strcmp(cmd,"free")&&argc>=3) {
        uint64_t bytes=0;int rc=app_paths_free_bytes(argv[2],&bytes);
        printf("{\"rc\":%d,\"errno\":%d,\"bytes\":%llu}\n",rc,rc?errno:0,(unsigned long long)bytes);return 0;
    }
    if(!strcmp(cmd,"dirents")&&argc>=3) {
        /* dirents <hex>: FreeBSD 11 records parsed like the console path */
        static unsigned char buffer[70000];size_t n=strlen(argv[2])/2;
        if(n>sizeof(buffer)) return 3;
        for(size_t i=0;i<n;++i){unsigned v;sscanf(argv[2]+2*i,"%2x",&v);buffer[i]=(unsigned char)v;}
        char names[8][256];int count=app_paths_dirents_for_test(buffer,n,names,8);
        printf("{\"count\":%d,\"names\":[",count);
        for(int i=0;i<count&&i<8;++i) printf("%s\"%s\"",i?",":"",names[i]);
        printf("]}\n");return 0;
    }
    if(!strcmp(cmd,"list")&&argc>=3) {
        AppDir *d=app_dir_open(argv[2]);
        if(!d){printf("{\"rc\":-1,\"errno\":%d}\n",errno);return 0;}
        printf("{\"rc\":0,\"names\":[");const char *e;int first=1;unsigned type;
        while((e=app_dir_next(d,&type))) {printf("%s\"%s\"",first?"":",",e);first=0;}
        int error=errno;app_dir_close(d);MemoryStats m;memory_stats(&m);
        printf("],\"errno\":%d,\"managed_end\":%llu}\n",error,(unsigned long long)m.current);return 0;
    }
    if(!strcmp(cmd,"mkdirs")&&argc>=3) {
        int rc=app_paths_mkdirs(argv[2],argc>=4?(unsigned)strtoul(argv[3],NULL,8):0700);
        printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);return 0;
    }
    return 2;
}
