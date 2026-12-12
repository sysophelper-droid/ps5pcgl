/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/vc_redist.c (docs/VC_REDIST.md): one command per run, one JSON line out (memory = managed bytes left).
 *   extract <installer> <arch> <out_dir> <work_dir> <name>...   prepare <game_root> <program> <builtin_dir|-> <work_dir> */
#include "vc_redist.h"
#include "memory_budget.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static unsigned long long left(void){MemoryStats m;memory_stats(&m);return (unsigned long long)m.current;}
int main(int argc,char **argv){
    if(argc>=7&&!strcmp(argv[1],"extract")){
        uint32_t found=0;unsigned cont=0;int w=vc_redist_extract(argv[2],(const char *const *)argv+6,(unsigned)(argc-6),atoi(argv[3]),argv[4],argv[5],&found,&cont);
        printf("{\"written\":%d,\"found\":%u,\"containers\":%u,\"errno\":%d,\"memory\":%llu}\n",w,found,cont,w<0?errno:0,left());return 0;}
    if(argc==6&&!strcmp(argv[1],"prepare")){
        VcRedistReport r;int rc=vc_redist_prepare(argv[2],argv[3],strcmp(argv[4],"-")?argv[4]:NULL,argv[5],&r);
        printf("{\"rc\":%d,\"result\":%d,\"error\":%d,\"files\":%u,\"missing\":%u,\"installers\":%u,\"containers\":%u,\"memory\":%llu}\n",
               rc,r.result,r.error,r.files,r.missing,r.installers,r.containers,left());return 0;}
    if(argc==7&&!strcmp(argv[1],"prepare-pool")){   /* prepare-pool <game_root> <program> <builtin_dir|-> <work_dir> <pool> (M1) */
        VcRedistReport r;int rc=vc_redist_prepare_pool(argv[2],argv[3],strcmp(argv[4],"-")?argv[4]:NULL,argv[5],argv[6],&r);
        printf("{\"rc\":%d,\"result\":%d,\"error\":%d,\"files\":%u,\"missing\":%u,\"pooled\":%u,\"memory\":%llu}\n",
               rc,r.result,r.error,r.files,r.missing,r.pooled,left());return 0;}
    return 2;}
