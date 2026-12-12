/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness of src/local_games.c (tests/test_local_games.py). One JSON line per command on stdout, diagnostics as
 * {"diag":event,"result":r,"error":e} lines on stderr.
 *   scan <data> <usb_parent> <local_dir|-> <registry_dir|-> [times] [collide] [remove=<abs dir>] [readdirfail=<n>]
 *   walk <dir>        files seen by local_games_walk
 *   clean <name>      local_games_clean_name
 *   assign <registry_dir|-> [collide] key...   numbers of keys (saved afterwards) */
#ifndef LOCAL_GAMES_TEST
#define LOCAL_GAMES_TEST
#endif
#include "local_games.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
void diag_emit(diag_event event,int result,int error){fprintf(stderr,"{\"diag\":%d,\"result\":%d,\"error\":%d}\n",(int)event,result,error);}
static void js(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}
static uint32_t collide_hash(const char *key){(void)key;return 7u;}
static char remove_dir[4096];
static void hook(const char *dir){
    if(remove_dir[0]&&!strcmp(dir,remove_dir)){char cmd[4200];snprintf(cmd,sizeof(cmd),"rm -rf '%s'",remove_dir);if(system(cmd)){}}}
static int visit(void *ctx,const char *rel,unsigned depth,uint64_t size){int *first=ctx;printf("%s{\"path\":",*first?"":",");js(rel);printf(",\"depth\":%u,\"size\":%llu}",depth,(unsigned long long)size);*first=0;return 0;}
int main(int argc,char **argv){
    if(argc<2)return 2;
    if(!strcmp(argv[1],"clean")&&argc>=3){char out[LOCAL_NAME_MAX+1];local_games_clean_name(argv[2],out,sizeof(out));printf("{\"name\":");js(out);printf(",\"len\":%zu}\n",strlen(out));return 0;}
    if(!strcmp(argv[1],"walk")&&argc>=3){int first=1;printf("{\"files\":[");int rc=local_games_walk(argv[2],visit,&first,NULL);int e=errno;printf("],\"rc\":%d,\"errno\":%d}\n",rc,rc<0?e:0);return 0;}
    if(!strcmp(argv[1],"numbers")&&argc>=4){   /* numbers <registry_dir> <capacity>: read-only copy (docs/GAME_DATA_CLEANUP.md) */
        unsigned cap=(unsigned)strtoul(argv[3],NULL,10),n=0;uint32_t *ids=memory_calloc(cap?cap:1,sizeof(*ids));if(!ids)return 3;
        errno=0;int rc=local_registry_numbers(argv[2],ids,cap,&n),e=errno;printf("{\"rc\":%d,\"errno\":%d,\"numbers\":[",rc,rc<0?e:0);
        for(unsigned i=0;i<n;++i)printf("%s%u",i?",":"",ids[i]);printf("]}\n");memory_free(ids);return 0;}
    if(!strcmp(argv[1],"assign")&&argc>=3){
        LocalRegistry r;int a=3;if(argc>3&&!strcmp(argv[3],"collide")){local_games_set_hash_for_test(collide_hash);++a;}
        if(local_registry_load(&r,strcmp(argv[2],"-")?argv[2]:NULL))return 3;printf("{\"corrupt\":%d,\"numbers\":[",r.corrupt);
        for(int i=a;i<argc;++i){uint32_t n=0;int col=0;int rc=local_registry_assign(&r,argv[i],&n,&col);printf("%s[%d,%u,%d,%d]",i>a?",":"",rc,n,col,rc?errno:0);}
        int s=local_registry_save(&r);printf("],\"save\":%d,\"count\":%u}\n",s,r.count);local_registry_free(&r);
        MemoryStats m;memory_stats(&m);return m.current?4:0;}
    if(!strcmp(argv[1],"scan")&&argc>=6){
        int times=argc>6?atoi(argv[6]):1;
        for(int i=7;i<argc;++i){if(!strcmp(argv[i],"collide"))local_games_set_hash_for_test(collide_hash);
            else if(!strncmp(argv[i],"readdirfail=",12))local_games_set_readdir_fail_for_test((unsigned)atoi(argv[i]+12));
            else if(!strncmp(argv[i],"remove=",7)){snprintf(remove_dir,sizeof(remove_dir),"%s",argv[i]+7);local_games_set_folder_hook_for_test(hook);}}
        storage_targets_set_roots_for_test(argv[2],argv[3],0);
        MemoryStats m0;memory_stats(&m0);
        for(int t=0;t<times;++t){
            StorageTargetList list;memset(&list,0,sizeof(list));storage_targets_refresh(&list);
            LocalRegistry reg;if(local_registry_load(&reg,strcmp(argv[5],"-")?argv[5]:NULL)){printf("{\"rc\":-9}\n");return 3;}
            LocalGameTable tab;int rc=local_games_scan(&list,strcmp(argv[4],"-")?argv[4]:NULL,&reg,NULL,&tab);int e=errno;
            printf("{\"rc\":%d,\"errno\":%d,\"corrupt\":%d,\"registry\":%u,\"games\":[",rc,rc?e:0,reg.corrupt,reg.count);
            for(uint32_t i=0;!rc&&i<tab.count;++i){const LocalGame *g=&tab.games[i];
                printf("%s{\"id\":%u,\"target\":%u,\"root\":%u,\"arch\":%u,\"problem\":%u,\"complete\":%u,\"size\":%llu,\"exe\":",i?",":"",g->id,g->target_id,g->root_kind,g->arch,g->problem,g->size_complete,(unsigned long long)g->size_bytes);
                js(g->exe);printf(",\"name\":");js(g->name);printf(",\"dir\":");js(g->dir);printf(",\"found\":%d}",local_games_find(&tab,g->id)==g);}
            const LocalScanStats *s=&tab.stats;
            printf("],\"stats\":{\"roots\":%u,\"absent\":%u,\"folders\":%u,\"games\":%u,\"no_exe\":%u,\"unsupported\":%u,\"invalid\":%u,\"symlinks\":%u,"
                   "\"limit_games\":%u,\"limit_entries\":%u,\"limit_exe\":%u,\"duplicates\":%u,\"collisions\":%u,\"new\":%u,\"full\":%u}",
                   s->roots_scanned,s->roots_absent,s->folders,s->games,s->no_exe,s->unsupported,s->invalid_names,s->skipped_symlinks,s->limit_games,
                   s->limit_entries,s->limit_exe,s->duplicates,s->collisions,s->registry_new,s->registry_full);
            ContractApp *apps=NULL;uint32_t n=0;int ar=rc?-1:local_games_to_apps(&tab,&apps,&n);
            printf(",\"apps\":%u,\"apps_rc\":%d",n,ar);memory_free(apps);
            local_games_table_free(&tab);local_registry_free(&reg);
            MemoryStats m;memory_stats(&m);printf(",\"memory\":%llu}\n",(unsigned long long)(m.current-m0.current));
        }
        return 0;
    }
    return 2;
}
