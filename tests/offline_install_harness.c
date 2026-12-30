/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "offline_install.h"
#include "local_games.h"
#include "diagnostics.h"
#include "memory_budget.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
typedef struct {atomic_int cancel;uint64_t total,done;int cancel_after;} Progress;
static void progress(void *ctx,uint64_t done,uint64_t total){
    Progress *p=ctx;p->done=done;p->total=total;
    if(done&&p->cancel_after==2)_Exit(42);  /* simulate process loss during a write */
    if(done&&p->cancel_after)atomic_store(&p->cancel,1);
}
int main(int argc,char **argv){
    if(argc!=5)return 2;
    if(!strcmp(argv[3],"moved")){
        printf("result %d\n",offline_install_moved(argv[4],argv[1]));
        MemoryStats stats;memory_stats(&stats);printf("memory %llu\n",(unsigned long long)stats.current);
        return 0;
    }
    StorageTargetList targets={0};storage_targets_set_roots_for_test(argv[1],argv[2],0);
    storage_targets_refresh(&targets);
    targets.targets[1].fs=STORAGE_FS_EXFAT;
    if(!strcmp(argv[3],"low-space"))storage_targets_set_internal_reserve(UINT64_MAX);
    for(unsigned i=1;i<targets.count&&i<STORAGE_TARGET_MAX;++i)if(targets.targets[i].kind==STORAGE_KIND_USB)targets.targets[i].fs=STORAGE_FS_EXFAT;
    /* "usb": install onto the source drive itself; "scan": only the local scan with the registry keys. */
    uint32_t target=!strcmp(argv[3],"usb")?STORAGE_ID_USB(0):STORAGE_ID_INTERNAL;int scan_only=!strcmp(argv[3],"scan");
    Progress p={0};p.cancel_after=!strcmp(argv[3],"cut")?2:!strcmp(argv[3],"cancel");
    OfflineCatalog catalog;offline_scan(&targets,&p.cancel,&catalog);
    InnoInfo *report=memory_calloc(1,sizeof(*report));if(!report)return 3;
    int result=-1;unsigned skipped=0;uint64_t bytes=0;
    for(unsigned i=0;i<catalog.count;++i){
        OfflineSource *s=&catalog.sources[i];
        printf("installer %u %s [%s] sized %d %llu %u\n",s->row.status,s->row.name,s->row.version,s->row.sized,
               (unsigned long long)s->row.bytes,s->row.files);
        if(s->row.packed)printf("packed %llu dirs %u\n",(unsigned long long)s->row.packed,s->row.dirs);
        if(!scan_only&&!strcmp(argv[4],s->relative)){
            if(!strcmp(argv[3],"replaced"))++s->ino;
            if(!strcmp(argv[3],"changed"))++s->directory_crc;
            result=offline_install_run(&targets,s,target,&p.cancel,progress,&p,report);printf("external %u\n",report->external);
            skipped=report->skipped;bytes=report->bytes;
            for(unsigned k=0;k<report->skipped_listed;++k)printf("skipped %s\n",report->skipped_paths[k]);
        }
    }
    printf("result %d %u %llu %llu %llu\n",result,skipped,(unsigned long long)bytes,(unsigned long long)p.done,(unsigned long long)p.total);
    if(!result||scan_only){
        LocalRegistry registry;LocalGameTable local;
        if(!local_registry_load(&registry,NULL)){
            if(!local_games_scan(&targets,NULL,&registry,NULL,&local)){
                for(unsigned i=0;i<local.count;++i)printf("registered %u %s\n",local.games[i].id,local.games[i].name);
                for(unsigned i=0;i<local.count;++i)printf("program %s\n",local.games[i].exe);
                for(unsigned i=0;i<registry.count;++i)printf("key %.*s\n",(int)registry.entries[i].length,registry.pool+registry.entries[i].offset);
                local_games_table_free(&local);
            }
            local_registry_free(&registry);
        }
    }
    memory_free(report);MemoryStats stats;memory_stats(&stats);printf("memory %llu\n",(unsigned long long)stats.current);
    return 0;
}
