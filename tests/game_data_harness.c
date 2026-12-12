/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness for src/game_data.c (ASan/UBSan, docs/GAME_DATA_CLEANUP.md). Roots: <work>/private (active private root) and
 * <work>/pw (prospero-win). Commands print one JSON line each:
 *   scan <work> <keep_local> <measure> [keep ids...]   remove <work> <path>   purge <work> <appid> */
#include "app_paths.h"
#include "diagnostics.h"
#include "game_data.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned events,bad,codes[32];
void diag_emit(diag_event event,int result,int error){(void)error;++events;if(event!=DIAG_GAME_DATA||result<0||result>=32)++bad;else ++codes[result];}
static char legacy[1100],pw[1100];
static void roots(const char *work){
    snprintf(legacy,sizeof(legacy),"%s/private",work);snprintf(pw,sizeof(pw),"%s/pw",work);
    app_paths_set_roots_for_test(legacy,NULL,NULL,pw,NULL);
}
static void tail(void){
    MemoryStats m;memory_stats(&m);printf(",\"diag_bad\":%u,\"codes\":[",bad);
    for(unsigned i=0;i<32;++i)printf("%s%u",i?",":"",codes[i]);printf("],\"managed_end\":%llu}\n",(unsigned long long)m.current);
}
int main(int argc,char **argv)
{
    if(argc<3)return 2;
    roots(argv[2]);
    if(!strcmp(argv[1],"scan")&&argc>=5){
        uint32_t keep[64];unsigned n=0;for(int i=5;i<argc&&n<64;++i)keep[n++]=(uint32_t)strtoul(argv[i],NULL,0);
        GameDataScan *s=memory_calloc(1,sizeof(*s));if(!s)return 3;
        errno=0;int rc=game_data_scan(keep,n,atoi(argv[3]),atoi(argv[4]),s,NULL),error=rc?errno:0;
        printf("{\"cmd\":\"scan\",\"rc\":%d,\"errno\":%d,\"count\":%u,\"bytes\":%llu,\"at_least\":%u,\"more\":%u,\"kept\":%u,\"skipped\":%u,\"items\":[",
               rc,error,s->count,(unsigned long long)s->bytes,s->at_least,s->more,s->kept,s->skipped);
        for(uint32_t i=0;i<s->count;++i)printf("%s{\"appid\":%u,\"parts\":%u,\"bytes\":%llu}",i?",":"",s->items[i].appid,s->items[i].parts,(unsigned long long)s->items[i].bytes);
        printf("]");memory_free(s);tail();return 0;
    }
    if(!strcmp(argv[1],"remove")&&argc>=4){
        uint64_t bytes=0;errno=0;int rc=game_data_remove_dir(argv[3],&bytes),error=rc?errno:0;
        printf("{\"cmd\":\"remove\",\"rc\":%d,\"errno\":%d,\"bytes\":%llu",rc,error,(unsigned long long)bytes);tail();return 0;
    }
    if(!strcmp(argv[1],"purge")&&argc>=4){
        GameDataResult r;errno=0;int rc=game_data_purge((uint32_t)strtoul(argv[3],NULL,0),&r),error=rc?errno:0;
        printf("{\"cmd\":\"purge\",\"rc\":%d,\"errno\":%d,\"parts\":%u,\"failed\":%u,\"bytes\":%llu",rc,error,r.parts,r.failed,(unsigned long long)r.bytes);
        tail();return 0;
    }
    return 2;
}
