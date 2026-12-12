/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/physx_redist.c (docs/PHYSX.md): one command per run, one JSON line out.
 *   extract <installer> <out_dir> <name>...   prepare <game_root> <program_dir>   mentions <path> <needle> <limit>
 *   system <game_root> <program_dir> <program> <engines_dir>   fragment <windows_dir> */
#include "physx_redist.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc,char **argv){
    if(argc>=5&&!strcmp(argv[1],"extract")){
        unsigned found=0,cabs=0;int w=physx_redist_extract(argv[2],(const char *const *)argv+4,(unsigned)(argc-4),argv[3],&found,&cabs);
        printf("{\"written\":%d,\"found\":%u,\"cabinets\":%u,\"errno\":%d}\n",w,found,cabs,w<0?errno:0);return 0;}
    if(argc==4&&!strcmp(argv[1],"prepare")){
        PhysxReport r;int rc=physx_redist_prepare(argv[2],argv[3],&r);
        printf("{\"rc\":%d,\"result\":%d,\"error\":%d,\"files\":%u,\"cabinets\":%u,\"installers\":%u}\n",rc,r.result,r.error,r.files,r.cabinets,r.installers);return 0;}
    if(argc==6&&!strcmp(argv[1],"system")){
        PhysxReport r;int rc=physx_redist_system(argv[2],argv[3],argv[4],argv[5],&r);
        printf("{\"rc\":%d,\"result\":%d,\"error\":%d,\"files\":%u,\"cabinets\":%u,\"installers\":%u}\n",rc,r.result,r.error,r.files,r.cabinets,r.installers);return 0;}
    if(argc==3&&!strcmp(argv[1],"fragment")){
        char out[1024];size_t n=0;int rc=physx_redist_registry_fragment(argv[2],out,sizeof(out),&n);
        if(rc){printf("{\"rc\":-1}\n");return 0;}
        fwrite(out,1,n,stdout);return 0;}
    if(argc==5&&!strcmp(argv[1],"mentions")){printf("{\"mentions\":%d}\n",physx_redist_file_mentions(argv[2],argv[3],(size_t)strtoull(argv[4],NULL,10)));return 0;}
    return 2;}
