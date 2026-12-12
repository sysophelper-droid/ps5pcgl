/* SPDX-License-Identifier: GPL-3.0-or-later
 * Harness for src/install_script.c: "fragment <dir> <script>..." prints the fragment ("fragment@<language>" with the game
 * language); "apply <game> <dir> <prefix> [language]". */
#include "install_script.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
int main(int argc,char **argv){
    if(argc>=4&&!strncmp(argv[1],"fragment",8)&&(!argv[1][8]||argv[1][8]=='@')){
        static char buf[4][1<<16];const char *texts[4];size_t sizes[4];unsigned n=0;
        for(int i=3;i<argc&&n<4;++i){FILE *f=fopen(argv[i],"rb");if(!f)return 2;sizes[n]=fread(buf[n],1,sizeof(buf[n]),f);fclose(f);texts[n]=buf[n];++n;}
        static char out[1<<18];size_t size=0;InstallScriptReport r;
        int rc=argv[1][8]?install_script_fragment_language(texts,sizes,n,argv[2],argv[1]+9,out,sizeof(out),&size,&r)
                         :install_script_fragment(texts,sizes,n,argv[2],out,sizeof(out),&size,&r);
        MemoryStats s;memory_stats(&s);if(s.current)return 4;
        printf("%d %u %u %u\n",rc,r.scripts,r.values,r.skipped);fwrite(out,1,size,stdout);return 0;}
    if((argc==5||argc==6)&&!strcmp(argv[1],"apply")){
        InstallScriptReport r;int rc=argc==6?install_script_apply_language(argv[2],argv[3],argv[5],argv[4],&r):install_script_apply(argv[2],argv[3],argv[4],&r);
        MemoryStats s;memory_stats(&s);
        printf("{\"rc\":%d,\"errno\":%d,\"values\":%u,\"skipped\":%u,\"memory\":%llu}\n",rc,rc<0?errno:0,r.values,r.skipped,(unsigned long long)s.current);return 0;}
    return 2;}
