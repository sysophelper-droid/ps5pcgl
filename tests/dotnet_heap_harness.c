/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/dotnet_heap.c: "text <file>" prints the rc and the new text; "limit <root>" runs the folder walk. */
#include "dotnet_heap.h"
#include "memory_budget.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc,char **argv){
    if(argc==3&&!strcmp(argv[1],"text")){
        FILE *f=fopen(argv[2],"rb");if(!f)return 2;static char buf[1<<17];size_t n=fread(buf,1,sizeof(buf),f);fclose(f);
        char *out=NULL;size_t m=0;int rc=dotnet_heap_with_limit(buf,n,&out,&m);
        printf("%d\n",rc);if(out){fwrite(out,1,m,stdout);memory_free(out);}return 0;}
    if(argc==3&&!strcmp(argv[1],"limit")){
        DotnetHeapReport r;int rc=dotnet_heap_limit(argv[2],&r);MemoryStats s;memory_stats(&s);
        printf("{\"rc\":%d,\"found\":%u,\"changed\":%u,\"refused\":%u,\"error\":%d,\"memory\":%llu}\n",rc,r.found,r.changed,r.refused,r.error,(unsigned long long)s.current);return 0;}
    return 2;}
