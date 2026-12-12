/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/d3dx_native.c: "name <dll>", "add <name>...", "imports <dir> <arch>",
 * "sync <cache> <prefix> <arch> <roots|-> <siblings|-> <name>..." (roots/siblings ':'-separated); the memory back at zero. */
#include "d3dx_native.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static unsigned split(char *s,const char **out,unsigned max){unsigned n=0;if(!strcmp(s,"-"))return 0;for(char *t=strtok(s,":");t&&n<max;t=strtok(NULL,":"))out[n++]=t;return n;}
int main(int argc,char **argv){
    if(argc==3&&!strcmp(argv[1],"name")){char out[D3DX_NATIVE_NAME];printf("%s\n",d3dx_native_name(argv[2],out)?"-":out);return 0;}
    if(argc>=2&&!strcmp(argv[1],"add")){D3dxNativeSet s;memset(&s,0,sizeof(s));int bad=0;for(int i=2;i<argc;++i)bad+=d3dx_native_add(&s,argv[i])!=0;
        printf("%d",bad);for(unsigned i=0;i<s.count;++i)printf(" %s",s.names[i]);printf("\n");return 0;}
    if(argc==4&&!strcmp(argv[1],"imports")){D3dxNativeSet s;memset(&s,0,sizeof(s));s.arch=atoi(argv[3]);int n=d3dx_native_imports(argv[2],&s);
        printf("%d",n);for(unsigned i=0;i<s.count;++i)printf(" %s",s.names[i]);printf("\n");return 0;}
    if(argc>=7&&!strcmp(argv[1],"sync")){
        D3dxNativeSet s;memset(&s,0,sizeof(s));s.arch=atoi(argv[4]);for(int i=7;i<argc;++i)if(d3dx_native_add(&s,argv[i]))return 3;
        const char *roots[8],*sib[8];unsigned nr=split(argv[5],roots,8),ns=split(argv[6],sib,8);uint32_t present=0;D3dxNativeReport r;
        int rc=d3dx_native_sync(argv[2],roots,nr,sib,ns,argv[3],&s,&present,&r);int e=errno;MemoryStats m;memory_stats(&m);
        printf("{\"rc\":%d,\"errno\":%d,\"present\":%u,\"wanted\":%u,\"cached\":%u,\"extracted\":%u,\"copied\":%u,\"in_prefix\":%u,\"missing\":%u,\"removed\":%u,\"memory\":%llu,\"names\":[",
               rc,rc?e:0,(unsigned)present,r.wanted,r.cached,r.extracted,r.copied,r.present,r.missing,r.removed,(unsigned long long)m.current);
        for(unsigned i=0;i<s.count;++i)printf("%s\"%s\"",i?",":"",s.names[i]);printf("]}\n");return 0;}
    return 2;}
